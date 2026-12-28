#ifndef VNOTEX_MOMOSTICKER_H
#define VNOTEX_MOMOSTICKER_H

#include "sticker.h"

class QEvent;
class QLabel;
class QPlainTextEdit;
class QShowEvent;
class QToolButton;

namespace vnotex {

class MomoStickerController;

class MomoSticker : public Sticker {
  Q_OBJECT

public:
  explicit MomoSticker(ServiceLocator &p_services, QWidget *p_parent = nullptr);
  ~MomoSticker() override = default;

  QString typeId() const override;
  QString titleText() const override;

protected:
  void showEvent(QShowEvent *p_event) override;
  bool eventFilter(QObject *p_object, QEvent *p_event) override;

private:
  void updateState();
  void refreshIcons();
  void chooseFile();
  void submitMemo();

  MomoStickerController *m_controller = nullptr;
  QPlainTextEdit *m_editor = nullptr;
  QToolButton *m_settings = nullptr;
  QLabel *m_message = nullptr;
  QString m_pendingRecordText;
  int m_pendingRecordToken = 0;
  bool m_initialized = false;
};

} // namespace vnotex

#endif // VNOTEX_MOMOSTICKER_H
