#include "codeblockhighlightcontroller.h"

#include <QFutureWatcher>
#include <QPointer>
#include <QStringList>
#include <QStringView>
#include <QtConcurrent/QtConcurrentRun>

#include <array>
#include <atomic>
#include <utility>

#include <core/servicelocator.h>
#include <core/services/bufferservice.h>

using namespace vnotex;

namespace {
using Cancellation = std::shared_ptr<std::atomic_bool>;

QJsonObject terminal(const QString &p_status, const QString &p_error = {}) {
  return {{QStringLiteral("status"), p_status},
          {QStringLiteral("blocks"), QJsonArray()},
          {QStringLiteral("themeClass"), QString()},
          {QStringLiteral("css"), QString()},
          {QStringLiteral("error"), p_error}};
}

bool validClass(const QString &p_class) {
  if (p_class.isEmpty())
    return false;
  for (qsizetype idx = 0; idx < p_class.size(); ++idx) {
    const auto ch = p_class.at(idx).unicode();
    if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' ||
          (idx > 0 && ((ch >= '0' && ch <= '9') || ch == '-'))))
      return false;
  }
  return true;
}

bool splitsSurrogate(QStringView p_source, qsizetype p_offset) {
  return p_offset > 0 && p_offset < p_source.size() &&
         p_source.at(p_offset - 1).isHighSurrogate() && p_source.at(p_offset).isLowSurrogate();
}
} // namespace

struct CodeBlockHighlightController::Output {
  // Members are destroyed in reverse order: the lease is the last thing released.
  std::shared_ptr<ProtectedBufferLease> lease;
  QJsonObject result;
  QStringList cssParts;
};

struct CodeBlockHighlightController::Input {
  struct Block {
    QString id;
    QString language;
    QString text;
  };
  vte::SyntaxHighlighting::ThemeSnapshot theme;
  QVector<Block> blocks;

  Output execute(const Cancellation &p_cancelled) const {
    Output output;
    const auto cancelled = [&]() { return p_cancelled->load(std::memory_order_relaxed); };
    if (cancelled()) {
      output.result = terminal(QStringLiteral("cancelled"));
      return output;
    }
    if (!theme.isValid() || !validClass(theme.className)) {
      output.result = terminal(QStringLiteral("error"), tr("Invalid native syntax theme."));
      return output;
    }
    // One thread-bound isolated engine per batch, never per block or source line.
    // In particular, protected work cannot populate an ordinary long-lived context.
    vte::SyntaxHighlighting syntax(theme);
    QJsonArray highlighted;
    QSet<QString> cssParts;
    QString css = theme.css;
    for (const auto &block : blocks) {
      auto result = syntax.highlight(QStringView(block.text), block.language, p_cancelled.get());
      if (cancelled() || result.cancelled) {
        output.result = terminal(QStringLiteral("cancelled"));
        output.cssParts.clear();
        return output;
      }
      if (!result.error.isEmpty()) {
        output.result = terminal(QStringLiteral("error"), result.error);
        output.cssParts.clear();
        return output;
      }
      QJsonArray styles;
      for (const auto &style : result.styles) {
        if (!validClass(style.className)) {
          output.result = terminal(QStringLiteral("error"), tr("Invalid native syntax style."));
          output.cssParts.clear();
          return output;
        }
        styles.append(style.className);
      }
      QJsonArray tokens;
      qsizetype previousEnd = 0;
      for (const auto &token : result.tokens) {
        if (cancelled()) {
          output.result = terminal(QStringLiteral("cancelled"));
          output.cssParts.clear();
          return output;
        }
        if (token.offset < previousEnd || token.offset > block.text.size() || token.length <= 0 ||
            token.length > block.text.size() - token.offset || token.styleIndex < 0 ||
            token.styleIndex >= result.styles.size() ||
            splitsSurrogate(QStringView(block.text), token.offset) ||
            splitsSurrogate(QStringView(block.text), token.offset + token.length)) {
          output.result = terminal(QStringLiteral("error"), tr("Invalid native syntax range."));
          output.cssParts.clear();
          return output;
        }
        tokens.append(QJsonArray{qint64(token.offset), qint64(token.length), token.styleIndex});
        previousEnd = token.offset + token.length;
      }
      highlighted.append(QJsonObject{{QStringLiteral("id"), block.id},
                                     {QStringLiteral("tokens"), tokens},
                                     {QStringLiteral("styles"), styles}});
      if (!result.css.isEmpty() && !cssParts.contains(result.css)) {
        cssParts.insert(result.css);
        output.cssParts.append(result.css);
        css += QLatin1Char('\n');
        css += result.css;
      }
    }
    if (cancelled()) {
      output.result = terminal(QStringLiteral("cancelled"));
      output.cssParts.clear();
    } else {
      output.result = {{QStringLiteral("status"), QStringLiteral("success")},
                       {QStringLiteral("blocks"), highlighted},
                       {QStringLiteral("themeClass"), theme.className},
                       {QStringLiteral("css"), css},
                       {QStringLiteral("error"), QString()}};
    }
    return output;
  }

  static QFuture<Output> run(Input p_input, Cancellation p_cancelled,
                             std::shared_ptr<ProtectedBufferLease> p_lease) {
    return QtConcurrent::run([input = std::move(p_input), cancelled = std::move(p_cancelled),
                              lease = std::move(p_lease)]() mutable {
      Output output;
      output.lease = std::move(lease);
      try {
        auto result = input.execute(cancelled);
        output.result = std::move(result.result);
        output.cssParts = std::move(result.cssParts);
      } catch (...) {
        output.result =
            terminal(QStringLiteral("error"), tr("Failed to highlight native code blocks."));
      }
      // A finished runnable can outlive its future. Drop every captured source first;
      // the result keeps the operation lease through GUI delivery or receiver destruction.
      input = {};
      return output;
    });
  }
};

struct CodeBlockHighlightController::Request {
  std::shared_ptr<ProtectedBufferLease> lease;
  Input input;
  QString id;
  QString generation;
  quint64 pageEpoch = 0;
  quint64 revision = 0;
  Cancellation cancelled = std::make_shared<std::atomic_bool>(false);
  bool settled = false;
};

CodeBlockHighlightController::CodeBlockHighlightController(
    ServiceLocator *p_services, const vte::SyntaxHighlighting::ThemeSnapshot &p_theme,
    QObject *p_parent)
    : QObject(p_parent), m_services(p_services), m_theme(p_theme) {
  clearStyles();
  if (auto *buffers = m_services ? m_services->get<BufferService>() : nullptr) {
    connect(buffers->asQObject(), SIGNAL(protectedLockingChanged(bool)), this,
            SLOT(onProtectedLockingChanged(bool)), Qt::DirectConnection);
  }
}

CodeBlockHighlightController::~CodeBlockHighlightController() {
  m_accepting = false;
  retire(false);
}

void CodeBlockHighlightController::clearStyles() {
  m_css = m_theme.css;
  m_cssParts.clear();
}

void CodeBlockHighlightController::setTheme(const vte::SyntaxHighlighting::ThemeSnapshot &p_theme) {
  m_theme = p_theme;
  ++m_revision;
  m_accepting = false;
  clearStyles();
  retire(true);
}

void CodeBlockHighlightController::setDocument(const QString &p_generation) {
  if (p_generation == m_generation)
    return;
  m_generation = p_generation;
  m_lastSettledId.clear();
  m_accepting = !m_generation.isEmpty();
  clearStyles();
  // Cancellation is control-only and still belongs to the old live browser round,
  // even though the native producer has already advanced to the new generation.
  retire(true);
}

void CodeBlockHighlightController::resetPage() {
  ++m_pageEpoch;
  m_generation.clear();
  m_lastSettledId.clear();
  m_accepting = false;
  clearStyles();
  retire(false);
}

void CodeBlockHighlightController::cancel() {
  m_accepting = false;
  clearStyles();
  retire(true);
}

void CodeBlockHighlightController::setProtectedView(bool p_protected) {
  if (m_protected == p_protected)
    return;
  m_protected = p_protected;
  m_buffer = {};
  m_authorize = {};
  m_revoked = p_protected;
  ++m_revision;
  m_accepting = false;
  clearStyles();
  retire(true);
}

void CodeBlockHighlightController::setProtectedContext(const Buffer2 &p_buffer,
                                                       std::function<bool()> p_authorize) {
  if (!m_protected)
    return;
  m_buffer = p_buffer;
  m_authorize = std::move(p_authorize);
  m_revoked = false;
  ++m_revision;
  m_accepting = false;
  clearStyles();
  retire(true);
}

void CodeBlockHighlightController::revokeProtected() {
  if (!m_protected)
    return;
  m_revoked = true;
  m_authorize = {};
  m_buffer = {};
  ++m_revision;
  cancel();
}

void CodeBlockHighlightController::onProtectedLockingChanged(bool p_locking) {
  if (p_locking)
    revokeProtected();
}

bool CodeBlockHighlightController::authorized(
    std::shared_ptr<ProtectedBufferLease> *p_lease) const {
  if (!m_protected)
    return true;
  auto *buffers = m_services ? m_services->get<BufferService>() : nullptr;
  if (m_revoked || !buffers || buffers->isProtectedLocking() || !m_authorize || !m_authorize() ||
      !m_buffer.isEncrypted() || !m_buffer.isValid())
    return false;
  auto lease = buffers->acquireProtectedLease(m_buffer);
  const bool valid = lease && lease->isCurrent();
  if (p_lease)
    *p_lease = std::move(lease);
  return valid;
}

void CodeBlockHighlightController::highlight(const QString &p_requestId,
                                             const QString &p_generation,
                                             const QJsonArray &p_blocks) {
  if ((m_active && m_active->id == p_requestId && m_active->generation == p_generation) ||
      (m_pending && m_pending->id == p_requestId && m_pending->generation == p_generation) ||
      (!m_lastSettledId.isEmpty() && p_generation == m_generation &&
       p_requestId == m_lastSettledId))
    return;
  std::shared_ptr<ProtectedBufferLease> lease;
  if (!m_accepting || p_generation.isEmpty() || p_generation != m_generation ||
      !authorized(&lease)) {
    emit highlighted(p_requestId, p_generation, terminal(QStringLiteral("cancelled")));
    return;
  }
  QString error;
  if (p_requestId.isEmpty() || p_requestId.size() > c_maxIdentifierUnits ||
      p_generation.size() > c_maxIdentifierUnits || p_blocks.size() > c_maxBlocks) {
    error = tr("Invalid code highlighting batch identity or block count.");
  }
  Input input;
  input.theme = m_theme;
  if (error.isEmpty())
    input.blocks.reserve(p_blocks.size());
  QSet<QString> ids;
  qsizetype sourceUnits = 0;
  for (const auto &value : p_blocks) {
    if (!error.isEmpty())
      break;
    const auto block = value.toObject();
    const auto idValue = block.value(QStringLiteral("id"));
    const auto languageValue = block.value(QStringLiteral("language"));
    const auto textValue = block.value(QStringLiteral("text"));
    const auto id = idValue.toString();
    const auto language = languageValue.toString();
    if (!value.isObject() || !idValue.isString() || id.isEmpty() ||
        id.size() > c_maxIdentifierUnits || ids.contains(id) || !languageValue.isString() ||
        language.size() > c_maxIdentifierUnits || !textValue.isString()) {
      error = tr("Invalid or duplicate code highlighting block.");
      break;
    }
    auto text = textValue.toString();
    const auto units = text.size();
    if (units > c_maxSourceUnits - sourceUnits) {
      error = tr("Code highlighting batch exceeds the source limit.");
      break;
    }
    sourceUnits += units;
    ids.insert(id);
    input.blocks.append({id, language, std::move(text)});
  }
  if (!error.isEmpty()) {
    m_lastSettledId = p_requestId;
    input = {};
    lease.reset();
    emit highlighted(p_requestId, p_generation, terminal(QStringLiteral("error"), error));
    return;
  }

  auto request = std::make_unique<Request>();
  request->lease = std::move(lease);
  request->input = std::move(input);
  request->id = p_requestId;
  request->generation = p_generation;
  request->pageEpoch = m_pageEpoch;
  request->revision = m_revision;
  // Retire before installing, but let any nested admission win over this request.
  const auto admission = ++m_admission;
  const QPointer<CodeBlockHighlightController> guard(this);
  retire(true);
  if (!guard)
    return;
  if (admission != m_admission || request->pageEpoch != m_pageEpoch ||
      request->revision != m_revision || request->generation != m_generation || !m_accepting ||
      !authorized()) {
    const auto id = request->id;
    const auto generation = request->generation;
    const bool livePage = request->pageEpoch == m_pageEpoch;
    request.reset();
    if (livePage)
      emit highlighted(id, generation, terminal(QStringLiteral("cancelled")));
    return;
  }
  m_pending = std::move(request);
  m_wasBusy = true;
  startNext();
}

void CodeBlockHighlightController::retire(bool p_notify) {
  struct Control {
    QString id;
    QString generation;
    quint64 epoch;
  };
  std::array<Control, 2> controls;
  size_t count = 0;
  if (m_active) {
    m_active->cancelled->store(true, std::memory_order_relaxed);
    if (!std::exchange(m_active->settled, true))
      controls[count++] = {m_active->id, m_active->generation, m_active->pageEpoch};
  }
  if (m_pending) {
    controls[count++] = {m_pending->id, m_pending->generation, m_pending->pageEpoch};
    // Release queued source before its lease and before reentrant terminal handlers.
    m_pending.reset();
  }
  if (!p_notify)
    return;
  const QPointer<CodeBlockHighlightController> guard(this);
  for (size_t idx = 0; idx < count; ++idx) {
    const auto &control = controls[idx];
    if (control.epoch != m_pageEpoch)
      continue;
    if (control.generation == m_generation)
      m_lastSettledId = control.id;
    emit highlighted(control.id, control.generation, terminal(QStringLiteral("cancelled")));
    if (!guard)
      return;
  }
  notifyDrained();
}

void CodeBlockHighlightController::startNext() {
  if (m_active || !m_pending || m_deliveries)
    return;
  if (!m_accepting || !authorized()) {
    cancel();
    return;
  }
  m_active = std::move(m_pending);
  auto *watcher = new QFutureWatcher<Output>();
  const QPointer<CodeBlockHighlightController> guard(this);
  connect(
      watcher, &QFutureWatcher<Output>::finished, watcher,
      [watcher, guard]() {
        auto output = watcher->future().takeResult();
        watcher->deleteLater();
        if (guard)
          guard->complete(std::move(output));
      },
      Qt::SingleShotConnection);
  watcher->setFuture(
      Input::run(std::move(m_active->input), m_active->cancelled, std::move(m_active->lease)));
}

void CodeBlockHighlightController::complete(Output p_output) {
  ++m_deliveries;
  auto request = std::move(m_active);
  const bool current = request->pageEpoch == m_pageEpoch && request->revision == m_revision &&
                       request->generation == m_generation && m_accepting && authorized() &&
                       (!p_output.lease || p_output.lease->isCurrent()) &&
                       !request->cancelled->load(std::memory_order_relaxed);
  const QPointer<CodeBlockHighlightController> guard(this);
  if (!request->settled && request->pageEpoch == m_pageEpoch) {
    if (!current) {
      p_output.result = terminal(QStringLiteral("cancelled"));
      p_output.cssParts.clear();
    } else if (p_output.result.value(QStringLiteral("status")) == QStringLiteral("success")) {
      for (const auto &css : p_output.cssParts) {
        if (!m_cssParts.contains(css)) {
          m_cssParts.insert(css);
          m_css += QLatin1Char('\n');
          m_css += css;
        }
      }
    }
    if (request->generation == m_generation)
      m_lastSettledId = request->id;
    emit highlighted(request->id, request->generation, p_output.result);
  }
  p_output.result = {};
  p_output.cssParts.clear();
  request.reset();
  p_output.lease.reset();
  if (!guard)
    return;
  --m_deliveries;
  startNext();
  if (guard)
    notifyDrained();
}

QString CodeBlockHighlightController::styleSheet() const { return m_css; }

bool CodeBlockHighlightController::isCurrent(const QString &p_generation) const {
  return m_accepting && !p_generation.isEmpty() && p_generation == m_generation && authorized();
}

bool CodeBlockHighlightController::isBusy() const { return m_active || m_pending || m_deliveries; }

void CodeBlockHighlightController::notifyDrained() {
  if (m_wasBusy && !isBusy()) {
    m_wasBusy = false;
    emit drained();
  }
}
