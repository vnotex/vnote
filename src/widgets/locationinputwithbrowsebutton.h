#ifndef LOCATIONINPUTWITHBROWSEBUTTON_H
#define LOCATIONINPUTWITHBROWSEBUTTON_H

#include <QFlags>
#include <QWidget>

class QLineEdit;
class QMenu;
class QPushButton;
namespace vnotex {
class LocationInputWithBrowseButton : public QWidget {
  Q_OBJECT
public:
  enum BrowseType { None = 0, File = 0x1, Folder = 0x2 };
  Q_DECLARE_FLAGS(BrowseTypes, BrowseType)

  explicit LocationInputWithBrowseButton(QWidget *p_parent = nullptr,
                                         const QString &p_defaultPath = QString());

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

signals:
  // Emitted when browse button is clicked and browseType() is BrowseType::None.
  void clicked();

  void textChanged(const QString &p_text);

private:
  void browse(BrowseType p_type);

  void updateBrowseMenu();

  // Returns cached browse path, or QDir::homePath() if none.
  static QString defaultBrowsePath();

  QLineEdit *m_lineEdit = nullptr;
  QPushButton *m_browseButton = nullptr;
  QMenu *m_browseMenu = nullptr;

  BrowseTypes m_browseType = BrowseType::None;
  QString m_browseTitle;
  QString m_browseFilter;
  QString m_defaultPath;

  static QString s_lastBrowsePath;
};
} // namespace vnotex

Q_DECLARE_OPERATORS_FOR_FLAGS(vnotex::LocationInputWithBrowseButton::BrowseTypes)

#endif // LOCATIONINPUTWITHBROWSEBUTTON_H
