#ifndef LINKINSERTDIALOG_H
#define LINKINSERTDIALOG_H

#include "scrolldialog.h"

#include <widgets/locationinputwithbrowsebutton.h>

#include <functional>

class QLineEdit;

namespace vnotex {
class ServiceLocator;
class LinkInsertDialog : public ScrollDialog {
  Q_OBJECT
public:
  LinkInsertDialog(const QString &p_title, const QString &p_linkText, const QString &p_linkUrl,
                   bool p_linkTextOptional, QWidget *p_parent = nullptr);

  QString getLinkText() const;

  QString getLinkUrl() const;

  // Edit only the URL. An empty URL can optionally remove an existing link.
  void setUrlOnly(bool p_allowEmpty = false);

  void setLocationSearchContext(ServiceLocator *p_services, const QString &p_currentNotebookId,
                                const QString &p_relativeBaseDir = QString(),
                                bool p_prependDotInRelativeLink = false,
                                const QString &p_currentBufferId = QString());

  void setResourceCreatedCallback(
      std::function<void(const LocationCreatedResource &p_resource)> p_callback);
  void setBrowseType(LocationInputWithBrowseButton::BrowseTypes p_type);
  void setCurrentBufferOutlineOverride(const QVector<FileOutlineItem> &p_items);

public slots:
  void accept() Q_DECL_OVERRIDE;

protected:
  void acceptedButtonClicked() Q_DECL_OVERRIDE;

  void showEvent(QShowEvent *p_event) Q_DECL_OVERRIDE;
private slots:
  void checkInput(bool p_autoCompleteText = true);

private:
  void setupUI(const QString &p_title, const QString &p_linkText, const QString &p_linkUrl);

  void commitAndAccept();

  bool m_linkTextOptional = false;
  bool m_urlOnly = false;
  bool m_userEditedLinkText = false;
  bool m_updatingLinkText = false;
  bool m_allowEmptyUrl = false;

  QLineEdit *m_linkTextEdit = nullptr;

  LocationInputWithBrowseButton *m_linkUrlEdit = nullptr;

  ServiceLocator *m_services = nullptr;
  QString m_currentNotebookId;
  QString m_relativeBaseDir;
  bool m_prependDotInRelativeLink = false;
};
} // namespace vnotex

#endif // LINKINSERTDIALOG_H
