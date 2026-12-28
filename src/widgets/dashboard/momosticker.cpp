#include "momosticker.h"

#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QShowEvent>
#include <QSizePolicy>
#include <QToolButton>
#include <QVBoxLayout>

#include <controllers/momostickercontroller.h>
#include <core/servicelocator.h>
#include <gui/services/themeservice.h>
#include <gui/utils/iconutils.h>

using namespace vnotex;

MomoSticker::MomoSticker(ServiceLocator &p_services, QWidget *p_parent)
    : Sticker(p_services, p_parent) {
  m_controller = new MomoStickerController(m_services, this);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);

  auto *toolbar = new QHBoxLayout();
  toolbar->setContentsMargins(0, 2, 0, 2);

  auto *sloganLabel = new QLabel(tr("Capture a thought, idea, or moment"), this);
  sloganLabel->setObjectName(QStringLiteral("momoStickerSlogan"));
  sloganLabel->setProperty("MutedText", true);
  toolbar->addWidget(sloganLabel);
  toolbar->addStretch(1);

  m_settings = new QToolButton(this);
  m_settings->setObjectName(QStringLiteral("momoStickerSettings"));
  m_settings->setText(tr("Settings"));
  m_settings->setAccessibleName(tr("Settings"));
  m_settings->setToolTip(tr("Choose an existing Momo file"));
  m_settings->setAutoRaise(true);
  m_settings->setToolButtonStyle(Qt::ToolButtonIconOnly);
  toolbar->addWidget(m_settings);
  layout->addLayout(toolbar);

  refreshIcons();
  if (auto *theme = m_services.get<ThemeService>()) {
    connect(theme, &ThemeService::themeChanged, this, &MomoSticker::refreshIcons);
  }

  m_editor = new QPlainTextEdit(this);
  m_editor->setObjectName(QStringLiteral("momoStickerEditor"));
  m_editor->setPlaceholderText(tr("Write a memo (Ctrl+Enter to record)"));
  m_editor->setAccessibleName(tr("Momo editor"));
  m_editor->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  m_editor->installEventFilter(this);
  layout->addWidget(m_editor, 1);
  setFocusProxy(m_editor);

  m_message = new QLabel(this);
  m_message->setObjectName(QStringLiteral("momoStickerMessage"));
  m_message->setProperty("SettingsDescription", true);
  m_message->setTextFormat(Qt::PlainText);
  m_message->setWordWrap(true);
  m_message->setMargin(4);
  m_message->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(m_message);

  connect(m_settings, &QToolButton::clicked, this, &MomoSticker::chooseFile);
  connect(m_controller, &MomoStickerController::memoRecorded, this,
          [this](int p_token, bool p_recorded) {
            if (p_token != m_pendingRecordToken) {
              return;
            }
            m_pendingRecordToken = 0;
            const bool clearInput = p_recorded && m_editor->toPlainText() == m_pendingRecordText;
            m_pendingRecordText.clear();
            if (clearInput) {
              m_editor->clear();
            }
          });
  connect(m_controller, &MomoStickerController::stateChanged, this, &MomoSticker::updateState);
  connect(m_controller, &MomoStickerController::errorOccurred, this, &MomoSticker::updateState);

  updateState();
}

QString MomoSticker::typeId() const { return QStringLiteral("momo"); }

QString MomoSticker::titleText() const { return tr("Momo"); }

void MomoSticker::showEvent(QShowEvent *p_event) {
  Sticker::showEvent(p_event);
  if (!m_initialized) {
    m_initialized = true;
    m_controller->initialize();
  } else {
    m_controller->refresh();
  }
}

bool MomoSticker::eventFilter(QObject *p_object, QEvent *p_event) {
  if (p_object == m_editor && p_event->type() == QEvent::KeyPress) {
    auto *keyEvent = static_cast<QKeyEvent *>(p_event);
    const bool isEnter = keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter;
    const auto mods = keyEvent->modifiers();
    if (isEnter && (mods & Qt::ControlModifier) && !(mods & (Qt::AltModifier | Qt::MetaModifier))) {
      keyEvent->accept();
      submitMemo();
      return true;
    }
  }
  return Sticker::eventFilter(p_object, p_event);
}

void MomoSticker::refreshIcons() {
  if (auto *theme = m_services.get<ThemeService>()) {
    const QVector<IconUtils::OverriddenColor> colors{
        {theme->paletteColor(QStringLiteral("widgets#toolbar#icon#fg")), QIcon::Normal},
        {theme->paletteColor(QStringLiteral("widgets#toolbar#icon#disabled#fg")), QIcon::Disabled}};
    m_settings->setIcon(
        IconUtils::fetchIcon(theme->getIconFile(QStringLiteral("settings.svg")), colors));
  }
}

void MomoSticker::updateState() {
  const bool ready = m_controller->isReady();
  const bool busy = m_controller->isBusy();

  m_editor->setEnabled(m_controller->canRecord());
  m_editor->setReadOnly(busy);
  m_settings->setEnabled(!busy);
  m_settings->setToolTip(m_controller->getFilePath().isEmpty()
                             ? tr("Choose an existing Momo file")
                             : tr("Choose an existing Momo file") + QLatin1Char('\n') +
                                   QDir::toNativeSeparators(m_controller->getFilePath()));

  QString message = m_controller->getError();
  if (message.isEmpty()) {
    if (busy) {
      message = ready ? tr("Recording memo...") : tr("Loading Momo...");
    } else if (!ready) {
      message = tr("Loading Momo...");
    }
  }
  m_message->setText(message);
  m_message->setVisible(!message.isEmpty());
}

void MomoSticker::chooseFile() {
  if (m_controller->isBusy()) {
    return;
  }
  const QString path = QFileDialog::getOpenFileName(
      this, tr("Choose Momo File"), m_controller->getFilePath(), tr("Momo files (*.momo)"));
  if (!path.isEmpty()) {
    m_controller->setFilePath(path);
  }
}

void MomoSticker::submitMemo() {
  if (m_controller->isBusy() || !m_controller->canRecord()) {
    return;
  }
  const QString body = m_editor->toPlainText();
  if (body.trimmed().isEmpty()) {
    return;
  }
  const QPointer<MomoSticker> self(this);
  const int token = m_controller->recordMemo(body);
  if (self) {
    m_pendingRecordToken = token;
    m_pendingRecordText = token ? body : QString();
  }
}
