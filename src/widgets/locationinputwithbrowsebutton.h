#ifndef LOCATIONINPUTWITHBROWSEBUTTON_H
#define LOCATIONINPUTWITHBROWSEBUTTON_H

#include <QFlags>
#include <QVector>
#include <QWidget>

#include <controllers/locationinputsearchcontroller.h>

#include <functional>

class QFrame;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QPushButton;

namespace vnotex {
class ServiceLocator;

class LocationInputWithBrowseButton : public QWidget {
  Q_OBJECT
public:
  enum BrowseType { None = 0, File = 0x1, Folder = 0x2 };
  Q_DECLARE_FLAGS(BrowseTypes, BrowseType)

  explicit LocationInputWithBrowseButton(QWidget *p_parent = nullptr,
                                         const QString &p_defaultPath = QString());
  ~LocationInputWithBrowseButton() override;

  QString text() const;

  void setText(const QString &p_text, bool p_literal = false);

  // True when the current text came directly from the OS file/folder picker (or explicit literal
  // setText) and has not been edited by the user since.
  bool isLiteralPath() const;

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

  void setResourceCreatedCallback(
      std::function<void(const LocationCreatedResource &p_resource)> p_callback);
  void setCurrentBufferOutlineOverride(const QVector<FileOutlineItem> &p_items);

  QString selectedCandidateNotebookId() const;

  QString selectedFilePath() const;

  QString selectedHeadingAnchor() const;

  QString selectedHeadingTitle() const;
  QString resolveCurrentBufferHeadingTitle(const QString &p_decodedAnchor) const;

  bool hasPendingCreation() const;

  QString pendingCreationLeafName() const;

  bool hasPendingAttachmentCreation() const;

  QString pendingAttachmentName() const;

  bool hasPendingNoteCreation() const;

  QString pendingNoteRelativePath() const;

  bool commitPendingCreation(QString *p_errorMsg = nullptr);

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

  void syncBrowsePermissions();

  // Returns cached browse path, or QDir::homePath() if none.
  static QString defaultBrowsePath();

  void ensureCandidatePopup();
  void dismissPopup();
  void dismissAndInvalidateSearch();
  void applyCandidates(const QVector<LocationSearchCandidate> &p_candidates);
  void showAndPositionPopup();
  void moveSelection(int p_delta);
  bool confirmCandidateItem(QListWidgetItem *p_item);
  bool completeCandidateItem(QListWidgetItem *p_item);
  bool isSelectableItem(const QListWidgetItem *p_item) const;
  void selectFirstSelectableItem();
  QIcon iconForCandidateKind(LocationSearchCandidate::Kind p_kind) const;

  QLineEdit *m_lineEdit = nullptr;
  QPushButton *m_browseButton = nullptr;
  QMenu *m_browseMenu = nullptr;

  BrowseTypes m_browseType = BrowseType::None;
  QString m_browseTitle;
  QString m_browseFilter;
  QString m_defaultPath;

  LocationInputSearchController *m_searchController = nullptr;
  QVector<LocationSearchCandidate> m_candidates;

  QFrame *m_candidatePopup = nullptr;
  QListWidget *m_candidateList = nullptr;
  bool m_suppressSearch = false;
  bool m_isLiteralPath = false;

  static QString s_lastBrowsePath;
};
} // namespace vnotex

Q_DECLARE_OPERATORS_FOR_FLAGS(vnotex::LocationInputWithBrowseButton::BrowseTypes)

#endif // LOCATIONINPUTWITHBROWSEBUTTON_H
