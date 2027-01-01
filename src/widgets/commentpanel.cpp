#include "commentpanel.h"

#include <QComboBox>
// The free functions below call QCoreApplication::translate() directly.
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <core/servicelocator.h>
#include <core/services/notificationservice.h>
#include <gui/utils/widgetutils.h>

#include "commentprovider.h"
#include "messageboxhelper.h"
#include "plaintextedit.h"
#include "propertydefs.h"

using namespace vnotex;

namespace {
// One intent per typing burst rather than per keystroke.
constexpr int c_textDebounceMs = 300;

constexpr int c_idRole = Qt::UserRole + 1;

// Longest quoted-text preview shown in the editor pane. A selection can span
// thousands of characters, and a word-wrapped QLabel's minimumSizeHint GROWS
// WITH ITS CONTENT -- which overrides the layout
// stretch factors, so a large highlight would push the comment list off the
// dock entirely. The full text stays available as the tooltip.
constexpr int c_maxAnchorPreviewChars = 140;

// Hard backstop for the same problem, independent of the preview length: in a
// very narrow dock even a short preview wraps to many lines. Expressed in text
// lines so it follows the theme font and DPI.
constexpr int c_maxAnchorPreviewLines = 4;

QString truncated(const QString &p_text, int p_maxChars) {
  if (p_text.size() <= p_maxChars) {
    return p_text;
  }
  return p_text.left(p_maxChars).trimmed() + QStringLiteral("\u2026");
}

bool isSourceRangeType(const QString &p_type) {
  return p_type == MarkdownRangeAnchor::type() || p_type == AsciiDocRangeAnchor::type();
}

bool isDetachedSourceRange(const QJsonObject &p_anchor) {
  return isSourceRangeType(p_anchor.value(QStringLiteral("type")).toString()) &&
         MarkdownRangeAnchor::isDetached(p_anchor);
}

QString quoteText(const QJsonObject &p_anchor) {
  const auto type = p_anchor.value(QStringLiteral("type")).toString();
  if (isSourceRangeType(type)) {
    return MarkdownRangeAnchor::text(p_anchor);
  }
  return type == PdfQuadsAnchor::type() ? PdfQuadsAnchor::text(p_anchor) : QString();
}

QString detachedLabel(const QString &p_label) {
  return QCoreApplication::translate("CommentPanel", "Detached: %1").arg(p_label);
}

// What to show for a comment with no body of its own. Ink and text boxes have
// no quoted text, so without a per-type placeholder they would all read
// "(highlight)".
QString anchorPlaceholder(const QJsonObject &p_anchor) {
  const auto type = p_anchor.value(QStringLiteral("type")).toString();
  if (type == PdfInkAnchor::type()) {
    return QCoreApplication::translate("CommentPanel", "(drawing)");
  }
  if (type == PdfFreeTextAnchor::type()) {
    return QCoreApplication::translate("CommentPanel", "(empty text box)");
  }
  if (type == PdfQuadsAnchor::type() || isSourceRangeType(type)) {
    return QCoreApplication::translate("CommentPanel", "(highlight)");
  }
  return QCoreApplication::translate("CommentPanel", "(unsupported annotation)");
}

// One-line preview for the list row.
QString rowLabel(const Comment &p_comment) {
  QString body = p_comment.m_text.trimmed();
  if (body.isEmpty()) {
    // Only a highlight has quoted text to fall back on; ink and text boxes fall
    // through to the per-type placeholder below.
    body = quoteText(p_comment.m_anchor).trimmed();
  }
  body = truncated(body, c_maxAnchorPreviewChars);
  if (body.isEmpty()) {
    body = anchorPlaceholder(p_comment.m_anchor);
  }
  body.replace(QLatin1Char('\n'), QLatin1Char(' '));
  if (isDetachedSourceRange(p_comment.m_anchor)) {
    return detachedLabel(body);
  }
  const int page = anchorPage(p_comment.m_anchor);
  return page >= 0 ? QCoreApplication::translate("CommentPanel", "p.%1 ").arg(page + 1) + body
                   : body;
}

QString normalizeLineEndings(QString p_text) {
  p_text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  p_text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  return p_text;
}

// Prevent plain-text comment lines from opening unclosed CommonMark blocks
// (fenced code, raw HTML) or injecting headings into the exported document.
QString escapeMarkdownBlockLine(const QString &p_line) {
  int firstNonSpace = 0;
  while (firstNonSpace < p_line.size() && p_line.at(firstNonSpace) == QLatin1Char(' ')) {
    ++firstNonSpace;
  }
  if (firstNonSpace >= p_line.size() || firstNonSpace > 3) {
    return p_line;
  }

  const QStringView rest = QStringView(p_line).mid(firstNonSpace);
  const QChar ch = rest.at(0);
  if (rest.startsWith(QLatin1String("```")) || rest.startsWith(QLatin1String("~~~")) ||
      ch == QLatin1Char('#') || ch == QLatin1Char('[')) {
    QString escaped = p_line;
    escaped.insert(firstNonSpace, QLatin1Char('\\'));
    return escaped;
  }
  if (ch == QLatin1Char('<')) {
    QString escaped = p_line;
    escaped.replace(firstNonSpace, 1, QStringLiteral("&lt;"));
    return escaped;
  }
  if (ch == QLatin1Char('=') || ch == QLatin1Char('-')) {
    bool onlyMarkerAndSpaces = true;
    for (const QChar c : rest) {
      if (c != ch && c != QLatin1Char(' ') && c != QLatin1Char('\t')) {
        onlyMarkerAndSpaces = false;
        break;
      }
    }
    if (onlyMarkerAndSpaces) {
      QString escaped = p_line;
      escaped.insert(firstNonSpace, QLatin1Char('\\'));
      return escaped;
    }
  }
  return p_line;
}

QString formatBlockquote(const QString &p_text) {
  const QStringList lines = normalizeLineEndings(p_text).split(QLatin1Char('\n'));
  QStringList quoted;
  quoted.reserve(lines.size());
  for (const QString &line : lines) {
    if (line.isEmpty()) {
      quoted.append(QStringLiteral(">"));
    } else {
      quoted.append(QStringLiteral("> ") + escapeMarkdownBlockLine(line));
    }
  }
  return quoted.join(QLatin1Char('\n'));
}

QString formatCommentBody(const QString &p_text) {
  const QStringList lines = normalizeLineEndings(p_text).split(QLatin1Char('\n'));
  QStringList escaped;
  escaped.reserve(lines.size());
  for (const QString &line : lines) {
    escaped.append(escapeMarkdownBlockLine(line));
  }
  return escaped.join(QLatin1Char('\n'));
}
} // namespace

CommentPanel::CommentPanel(ServiceLocator &p_services, QWidget *p_parent)
    : QWidget(p_parent), m_services(p_services) {
  setupUI();
}

CommentPanel::~CommentPanel() {
  if (m_provider) {
    disconnect(m_provider.data(), nullptr, this, nullptr);
    flushPendingTextEdit();
  }
}

void CommentPanel::closeEvent(QCloseEvent *p_event) {
  flushPendingTextEdit();
  QWidget::closeEvent(p_event);
}

void CommentPanel::setupUI() {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);

  m_list = new QListWidget(this);
  m_list->setAlternatingRowColors(false);
  m_list->setSelectionMode(QAbstractItemView::SingleSelection);
  m_list->setContextMenuPolicy(Qt::CustomContextMenu);
  layout->addWidget(m_list, 3);

  m_stack = new QStackedWidget(this);
  layout->addWidget(m_stack, 2);

  m_emptyLabel = new QLabel(tr("Select a comment to edit its note"), m_stack);
  m_emptyLabel->setObjectName(QStringLiteral("CommentEmptyLabel"));
  m_emptyLabel->setWordWrap(true);
  m_emptyLabel->setAlignment(Qt::AlignCenter);
  // Muted via the shared dynamic property, never an inline stylesheet.
  WidgetUtils::setPropertyDynamically(m_emptyLabel, PropertyDefs::c_mutedText, true);
  m_stack->addWidget(m_emptyLabel);

  auto *editorPage = new QWidget(m_stack);
  auto *editorLayout = new QVBoxLayout(editorPage);
  editorLayout->setContentsMargins(4, 4, 4, 4);

  m_anchorLabel = new QLabel(editorPage);
  m_anchorLabel->setObjectName(QStringLiteral("CommentAnchorLabel"));
  m_anchorLabel->setTextFormat(Qt::PlainText);
  m_anchorLabel->setWordWrap(true);
  // Bound the quote both ways: the text is truncated (see updateEditorForSelection)
  // AND the widget is height-capped, because a wrapped QLabel reports a
  // content-sized minimumSizeHint that would otherwise beat the layout's stretch
  // factors and crowd out the comment list.
  m_anchorLabel->setMaximumHeight(m_anchorLabel->fontMetrics().lineSpacing() *
                                  c_maxAnchorPreviewLines);
  m_anchorLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  m_anchorLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  WidgetUtils::setPropertyDynamically(m_anchorLabel, PropertyDefs::c_mutedText, true);
  editorLayout->addWidget(m_anchorLabel);

  m_editor = new PlainTextEdit(editorPage);
  m_editor->setPlaceholderText(tr("Add a note..."));
  editorLayout->addWidget(m_editor, 1);

  auto *actionsLayout = new QHBoxLayout();
  m_colorBox = new QComboBox(editorPage);
  const auto colors = CommentColor::all();
  for (const auto &token : colors) {
    // Label is the translated display name; the DATA stays the raw token, which
    // is what reaches comments.json. Neither a translation NOR the swatch icon
    // may change what is stored.
    m_colorBox->addItem(swatchIcon(token), CommentColor::displayName(token), token);
  }
  actionsLayout->addWidget(m_colorBox);
  actionsLayout->addStretch();

  m_reattachButton = new QPushButton(tr("Reattach"), editorPage);
  m_reattachButton->setObjectName(QStringLiteral("CommentReattachButton"));
  m_reattachButton->setToolTip(tr("Select text in the document, then reattach this comment to it"));
  m_reattachButton->setFocusPolicy(Qt::TabFocus);
  m_reattachButton->hide();
  m_reattachButton->setEnabled(false);
  actionsLayout->addWidget(m_reattachButton);

  m_deleteButton = new QPushButton(tr("Delete"), editorPage);
  m_deleteButton->setObjectName(QStringLiteral("CommentDeleteButton"));
  actionsLayout->addWidget(m_deleteButton);
  editorLayout->addLayout(actionsLayout);

  m_stack->addWidget(editorPage);
  m_stack->setCurrentWidget(m_emptyLabel);

  m_textTimer = new QTimer(this);
  m_textTimer->setSingleShot(true);
  m_textTimer->setInterval(c_textDebounceMs);

  connect(m_list, &QListWidget::itemSelectionChanged, this, &CommentPanel::onRowActivated);
  connect(m_list, &QWidget::customContextMenuRequested, this,
          &CommentPanel::onListContextMenuRequested);
  connect(m_editor, &QPlainTextEdit::textChanged, this, [this]() {
    if (m_updating || !m_provider) {
      return;
    }
    // Capture the target NOW. See the m_pendingTextId comment in the header.
    const auto id = m_provider->getSelectedId();
    if (id.isEmpty()) {
      return;
    }
    m_pendingTextId = id;
    m_pendingText = m_editor->toPlainText();
    m_textTimer->start();
  });
  connect(m_textTimer, &QTimer::timeout, this, &CommentPanel::onTextEdited);
  connect(m_colorBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          &CommentPanel::onColorPicked);
  connect(m_reattachButton, &QPushButton::clicked, this, [this]() {
    const auto id = m_provider->getSelectedId();
    flushPendingTextEdit();
    emit m_provider->reattachRequested(id);
  });
  connect(m_deleteButton, &QPushButton::clicked, this, &CommentPanel::onDeleteClicked);
}

void CommentPanel::flushPendingTextEdit() {
  m_textTimer->stop();
  if (m_pendingTextId.isEmpty() || !m_provider) {
    m_pendingTextId.clear();
    m_pendingText.clear();
    return;
  }

  const auto id = m_pendingTextId;
  const auto text = m_pendingText;
  m_pendingTextId.clear();
  m_pendingText.clear();
  emit m_provider->textEditRequested(id, text);
}

QIcon CommentPanel::swatchIcon(const QString &p_token) const {
  return CommentColorSwatch::icon(m_resolve, p_token, 16, m_borderCss);
}

void CommentPanel::setSwatchResolver(CommentColorSwatch::ColorResolver p_resolve,
                                     QString p_borderCss) {
  // BOTH are re-supplied, not just the callback: the border travels as a value
  // and would otherwise outlive the theme it came from.
  m_resolve = std::move(p_resolve);
  m_borderCss = std::move(p_borderCss);

  if (!m_colorBox) {
    return;
  }
  // The icons are persistent, so they are rebuilt here rather than lazily. The
  // item DATA is untouched — only the decoration changes.
  for (int i = 0; i < m_colorBox->count(); ++i) {
    m_colorBox->setItemIcon(i, swatchIcon(m_colorBox->itemData(i).toString()));
  }
}

void CommentPanel::setExportFilePathProvider(ExportFilePathProvider p_provider) {
  m_exportFilePathProvider = std::move(p_provider);
}

QString CommentPanel::formatCommentsAsMarkdown(const CommentSet &p_comments) {
  if (p_comments.m_comments.isEmpty()) {
    return QString();
  }

  QStringList sections;
  sections.reserve(p_comments.m_comments.size() + 1);
  sections.append(QStringLiteral("# ") + tr("Comments"));

  for (int i = 0; i < p_comments.m_comments.size(); ++i) {
    const Comment &comment = p_comments.m_comments[i];
    const QString anchorType = comment.m_anchor.value(QStringLiteral("type")).toString();
    const int page = anchorPage(comment.m_anchor);

    QStringList metaParts;
    if (page >= 0) {
      metaParts.append(tr("Page %1").arg(page + 1));
    } else if (isDetachedSourceRange(comment.m_anchor)) {
      metaParts.append(tr("Detached"));
    }
    if (anchorType == PdfInkAnchor::type()) {
      metaParts.append(tr("Drawing"));
    } else if (!comment.hasKnownAnchorType()) {
      metaParts.append(tr("Unsupported annotation"));
    }

    const QString colorName = CommentColor::displayName(comment.m_color);
    QString meta = metaParts.join(QStringLiteral(" - "));
    if (!colorName.isEmpty()) {
      meta = meta.isEmpty() ? colorName : QStringLiteral("%1 (%2)").arg(meta, colorName);
    }

    QStringList blocks;
    blocks.append(meta.isEmpty() ? QStringLiteral("## %1").arg(i + 1)
                                 : QStringLiteral("## %1. %2").arg(i + 1).arg(meta));

    const QString quote = quoteText(comment.m_anchor).trimmed();
    if (!quote.isEmpty()) {
      blocks.append(formatBlockquote(quote));
    }

    const QString body = comment.m_text.trimmed();
    if (!body.isEmpty()) {
      blocks.append(formatCommentBody(body));
    }

    if (quote.isEmpty() && body.isEmpty()) {
      blocks.append(QStringLiteral("*%1*").arg(anchorPlaceholder(comment.m_anchor)));
    }

    sections.append(blocks.join(QStringLiteral("\n\n")));
  }

  return sections.join(QStringLiteral("\n\n")) + QLatin1Char('\n');
}

void CommentPanel::setCommentProvider(const QSharedPointer<CommentProvider> &p_provider) {
  if (m_provider == p_provider) {
    return;
  }

  // A pending keystroke belongs to the OLD provider; flush it before switching
  // or it would be applied to a different file's comment.
  flushPendingTextEdit();

  if (m_provider) {
    disconnect(m_provider.data(), nullptr, this, nullptr);
  }

  m_provider = p_provider;
  m_editorId.clear();

  if (m_provider) {
    connect(m_provider.data(), &CommentProvider::commentsChanged, this,
            &CommentPanel::onCommentsChanged);
    connect(m_provider.data(), &CommentProvider::selectionChanged, this,
            &CommentPanel::onSelectionChanged);
    connect(m_provider.data(), &CommentProvider::editableChanged, this,
            &CommentPanel::updateEditorForSelection);
    connect(m_provider.data(), &CommentProvider::flushPendingTextEditRequested, this,
            &CommentPanel::flushPendingTextEdit);
  }

  reload();
}

bool CommentPanel::hasComments() const { return m_hasComments; }

void CommentPanel::onCommentsChanged() { reload(); }

void CommentPanel::onSelectionChanged() {
  // The editor is about to be repainted with a different comment's text, so an
  // edit still in the debounce window has to be committed to its ORIGINAL
  // comment first.
  const auto id = m_provider ? m_provider->getSelectedId() : QString();
  if (!m_pendingTextId.isEmpty() && m_pendingTextId != id) {
    flushPendingTextEdit();
    // The flush re-enters through commentsChanged -> reload -> onSelectionChanged
    // with the pending edit already applied, so this pass can proceed normally.
  }

  m_updating = true;
  bool found = false;
  for (int i = 0; i < m_list->count(); ++i) {
    if (m_list->item(i)->data(c_idRole).toString() == id) {
      m_list->setCurrentRow(i);
      found = true;
      break;
    }
  }
  if (!found) {
    m_list->clearSelection();
    m_list->setCurrentRow(-1);
  }
  m_updating = false;

  updateEditorForSelection();
}

void CommentPanel::reload() {
  m_updating = true;
  m_list->clear();

  if (m_provider) {
    const auto &comments = m_provider->getComments().m_comments;
    for (const auto &comment : comments) {
      auto *item = new QListWidgetItem(rowLabel(comment), m_list);
      item->setData(c_idRole, comment.m_id);
      if (!comment.hasKnownAnchorType()) {
        // Carried through untouched, but not renderable here.
        item->setToolTip(tr("This comment was created by a newer version of VNote and "
                            "cannot be shown on the page"));
      } else if (!comment.m_text.isEmpty()) {
        item->setToolTip(comment.m_text);
      }
    }
  }
  m_updating = false;

  onSelectionChanged();

  const bool hasCommentsNow = m_provider && !m_provider->getComments().m_comments.isEmpty();
  if (m_hasComments != hasCommentsNow) {
    m_hasComments = hasCommentsNow;
    emit hasCommentsChanged(m_hasComments);
  }
}

QString CommentPanel::selectedId() const {
  auto *item = m_list->currentItem();
  return item ? item->data(c_idRole).toString() : QString();
}

void CommentPanel::updateEditorForSelection() {
  const bool editable = m_provider && m_provider->isEditable();
  m_editor->setReadOnly(!editable);
  m_colorBox->setEnabled(editable);
  m_deleteButton->setEnabled(editable);

  const auto id = m_provider ? m_provider->getSelectedId() : QString();
  const int idx = m_provider ? m_provider->getComments().indexOfId(id) : -1;
  const bool detached =
      idx >= 0 && isDetachedSourceRange(m_provider->getComments().m_comments[idx].m_anchor);
  m_reattachButton->setVisible(detached);
  m_reattachButton->setEnabled(detached && editable);
  if (idx < 0) {
    m_editorId.clear();
    m_stack->setCurrentWidget(m_emptyLabel);
    return;
  }

  const auto &comment = m_provider->getComments().m_comments[idx];

  m_updating = true;
  // Recomputed per update rather than only at setup: the theme stylesheet can
  // change the label's font after construction, and a cap derived from the
  // default font would then be wrong.
  m_anchorLabel->setMaximumHeight(m_anchorLabel->fontMetrics().lineSpacing() *
                                  c_maxAnchorPreviewLines);

  QString anchorText = quoteText(comment.m_anchor).trimmed();
  anchorText.replace(QLatin1Char('\n'), QLatin1Char(' '));

  const auto label =
      anchorText.isEmpty()
          ? anchorPlaceholder(comment.m_anchor)
          : QStringLiteral("\u201C%1\u201D").arg(truncated(anchorText, c_maxAnchorPreviewChars));
  m_anchorLabel->setText(detached ? detachedLabel(label) : label);
  m_anchorLabel->setToolTip(anchorText);

  // A moving or detached anchor can republish the old body while the user is
  // still typing. Leave the draft, cursor and undo history alone in that case.
  if (m_editorId != id ||
      (m_pendingTextId.isEmpty() && m_editor->toPlainText() != comment.m_text)) {
    m_editorId = id;
    m_editor->setPlainText(comment.m_text);
  }
  const int colorIdx = m_colorBox->findData(comment.m_color);
  m_colorBox->setCurrentIndex(colorIdx >= 0 ? colorIdx : 0);
  m_updating = false;

  m_stack->setCurrentIndex(1);
}

void CommentPanel::onRowActivated() {
  if (m_updating || !m_provider) {
    return;
  }
  // The synchronous text edit can rebuild the list and restore the OLD row.
  // Capture the user's destination before committing the previous draft.
  const auto id = selectedId();
  flushPendingTextEdit();
  emit m_provider->activateRequested(id);
}

void CommentPanel::onTextEdited() { flushPendingTextEdit(); }

void CommentPanel::onColorPicked(int p_index) {
  if (m_updating || !m_provider || p_index < 0) {
    return;
  }
  const auto id = m_provider->getSelectedId();
  if (id.isEmpty()) {
    return;
  }
  // A color change republishes the set, which repaints the editor; flush first
  // or the repaint would restore the last SAVED text over what is being typed.
  flushPendingTextEdit();
  emit m_provider->colorChangeRequested(id, m_colorBox->itemData(p_index).toString());
}

void CommentPanel::onDeleteClicked() {
  if (!m_provider) {
    return;
  }
  const auto id = m_provider->getSelectedId();
  if (id.isEmpty()) {
    return;
  }
  // Drop, do NOT flush: the comment is about to cease to exist, and writing to
  // it first would be a pointless round trip.
  if (m_pendingTextId == id) {
    m_textTimer->stop();
    m_pendingTextId.clear();
    m_pendingText.clear();
  } else {
    flushPendingTextEdit();
  }
  emit m_provider->deleteRequested(id);
}

void CommentPanel::onListContextMenuRequested(const QPoint &p_pos) {
  QMenu menu(this);
  auto *exportAction =
      menu.addAction(tr("Export as Markdown"), this, &CommentPanel::exportCommentsAsMarkdown);
  exportAction->setObjectName(QStringLiteral("CommentExportAsMarkdownAction"));
  exportAction->setEnabled(m_provider && !m_provider->getComments().m_comments.isEmpty());
  menu.exec(m_list->viewport()->mapToGlobal(p_pos));
}

void CommentPanel::exportCommentsAsMarkdown() {
  const auto provider = m_provider;
  if (!provider || provider->getComments().m_comments.isEmpty()) {
    return;
  }

  const QPointer<CommentPanel> self(this);
  flushPendingTextEdit();
  if (!self || m_provider != provider) {
    return;
  }

  bool flushOk = true;
  emit provider->flushBeforeExportRequested(&flushOk);
  if (!self || m_provider != provider) {
    return;
  }
  if (!flushOk) {
    MessageBoxHelper::notify(MessageBoxHelper::Warning,
                             tr("Failed to flush pending comment edits before export."), this);
    return;
  }
  if (provider->getComments().m_comments.isEmpty()) {
    return;
  }

  const QString markdown = formatCommentsAsMarkdown(provider->getComments());
  if (markdown.isEmpty()) {
    return;
  }

  const QString title = tr("Export as Markdown");
  const QString suggested = QStringLiteral("comments.md");
  const QString filter = tr("Markdown Files (*.md);;All Files (*)");
  const QString filePath = m_exportFilePathProvider
                               ? m_exportFilePathProvider(title, suggested, filter)
                               : QFileDialog::getSaveFileName(this, title, suggested, filter);
  if (filePath.isEmpty()) {
    return;
  }

  const QByteArray bytes = markdown.toUtf8();
  QSaveFile file(filePath);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(bytes) != bytes.size() ||
      !file.commit()) {
    MessageBoxHelper::notify(MessageBoxHelper::Warning,
                             tr("Failed to export comments to %1.").arg(filePath), this);
    return;
  }

  if (auto *notifications = m_services.get<NotificationService>()) {
    NotificationMessage msg;
    msg.m_category = QStringLiteral("comments");
    msg.m_severity = NotificationMessage::Severity::Success;
    msg.m_attention = NotificationMessage::Attention::Interrupt;
    msg.m_duration = NotificationMessage::Duration::Medium;
    msg.m_title = tr("Comments exported");
    msg.m_text = tr("Exported comments to %1").arg(QDir::toNativeSeparators(filePath));
    notifications->notify(std::move(msg));
  }
}
