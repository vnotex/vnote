#ifndef LOCATIONINPUTWITHBROWSEBUTTON_H
#define LOCATIONINPUTWITHBROWSEBUTTON_H

#include <QFlags>
#include <QMetaObject>
#include <QWidget>

#include <functional>

class QFrame;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QPushButton;
class QTimer;
namespace vnotex {
class Error;
class ServiceLocator;
struct SearchResult;

class LocationInputWithBrowseButton : public QWidget {
  Q_OBJECT
public:
  enum BrowseType { None = 0, File = 0x1, Folder = 0x2 };
  Q_DECLARE_FLAGS(BrowseTypes, BrowseType)

  explicit LocationInputWithBrowseButton(QWidget *p_parent = nullptr,
                                         const QString &p_defaultPath = QString());
  ~LocationInputWithBrowseButton() override;

  QString text() const;

  void setText(const QString &p_text);

  void selectAll();

  // Keep the path selectable while hiding the editing-only Browse button.
  void setReadOnly(bool p_readOnly);

  QString toolTip() const;

  void setToolTip(const QString &p_tip);

  void setPlaceholderText(const QString &p_text);

  // Set browse type flags and optional dialog title/filter.
  // When non-empty, the widget handles the browse dialog internally.
  // Combining File | Folder attaches a menu to choose between them.
  void setBrowseType(BrowseTypes p_type, const QString &p_title = QString(),
                     const QString &p_filter = QString());

  BrowseTypes browseType() const;

  void setSearchContext(ServiceLocator *p_services, const QString &p_currentNotebookId,
                        const QString &p_currentBufferId = QString());

  void setAttachmentCreatedCallback(
      std::function<void(const QString &p_filename, const QString &p_absolutePath)> p_callback);

  QString selectedCandidateNotebookId() const;

  bool hasPendingAttachmentCreation() const;

  QString pendingAttachmentName() const;

  bool commitPendingAttachment(QString *p_errorMsg = nullptr);

protected:
  bool eventFilter(QObject *p_watched, QEvent *p_event) override;

  void hideEvent(QHideEvent *p_event) override;

signals:
  // Emitted when browse button is clicked and browseType() is BrowseType::None.
  void clicked();

  void textChanged(const QString &p_text);

private:
  void browse(BrowseType p_type);

  void updateBrowseMenu();

  // Returns cached browse path, or QDir::homePath() if none.
  static QString defaultBrowsePath();

  void ensureCandidatePopup();
  void dismissAndInvalidateSearch();
  void refreshCandidates(bool p_immediate);
  void executeNodeSearch(const QString &p_notebookId, const QString &p_keyword,
                         quint64 p_requestId);
  void populateUsageCandidates();
  void populateNotebookCandidates(const QString &p_filter);
  void populateAttachmentCandidates(const QString &p_filter);
  bool canSearchAttachments(bool *p_canCreate = nullptr) const;
  void populateMessageCandidate(const QString &p_message);
  void populateFileCandidates(const QString &p_notebookId, const SearchResult &p_result);
  void showAndPositionPopup();
  void moveSelection(int p_delta);
  bool confirmCandidateItem(QListWidgetItem *p_item);
  bool isSelectableItem(const QListWidgetItem *p_item) const;
  void selectFirstSelectableItem();
  void handleSearchFinished(int p_token, const SearchResult &p_result);
  void handleSearchFailed(int p_token, const Error &p_error);
  void handleSearchCancelled(int p_token);

  QLineEdit *m_lineEdit = nullptr;
  QPushButton *m_browseButton = nullptr;
  QMenu *m_browseMenu = nullptr;

  BrowseTypes m_browseType = BrowseType::None;
  QString m_browseTitle;
  QString m_browseFilter;
  QString m_defaultPath;

  ServiceLocator *m_services = nullptr;
  QString m_currentNotebookId;
  QString m_currentBufferId;
  QString m_pendingCreateAttachmentName;
  std::function<void(const QString &, const QString &)> m_attachmentCreatedCallback;
  QString m_selectedCandidateNotebookId;
  QString m_pinnedNotebookId;
  QString m_pinnedNotebookName;
  QString m_pendingSearchNotebookId;
  QString m_pendingSearchKeyword;

  QFrame *m_candidatePopup = nullptr;
  QListWidget *m_candidateList = nullptr;
  QTimer *m_searchTimer = nullptr;

  QMetaObject::Connection m_searchFinishedConn;
  QMetaObject::Connection m_searchFailedConn;
  QMetaObject::Connection m_searchCancelledConn;

  int m_activeSearchToken = 0;
  quint64 m_searchRequestId = 0;
  bool m_suppressSearch = false;

  static QString s_lastBrowsePath;
};
} // namespace vnotex

Q_DECLARE_OPERATORS_FOR_FLAGS(vnotex::LocationInputWithBrowseButton::BrowseTypes)

#endif // LOCATIONINPUTWITHBROWSEBUTTON_H
