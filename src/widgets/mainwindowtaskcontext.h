#ifndef MAINWINDOWTASKCONTEXT_H
#define MAINWINDOWTASKCONTEXT_H

#include <functional>

#include <QString>

#include <core/services/itaskcontext.h>

class QWidget;

namespace vnotex {

// Production ITaskContext implementation backed by the MainWindow2 view layer.
// Supplies the live notebook/editor context so task variables (${notebook*},
// ${buffer*}, ${selectedText}, ${input:*}) resolve against the active view.
//
// Lives in the widget layer because promptString() needs QInputDialog;
// core_services is deliberately Qt-Widgets-free. The view state is still
// provided via accessor callbacks (supplied by MainWindow2) rather than direct
// widget pointers, so this stays decoupled from MainWindow2's own header.
// UI-thread only.
class MainWindowTaskContext : public ITaskContext {
public:
  using StringProvider = std::function<QString()>;
  using IntProvider = std::function<int()>;

  struct Providers {
    StringProvider currentNotebookId;
    StringProvider currentBufferPath;
    StringProvider currentBufferNotebookId;
    StringProvider currentBufferRelativePath;
    StringProvider selectedText;
    IntProvider currentLine;
    IntProvider currentColumn;
  };

  MainWindowTaskContext(Providers p_providers, QWidget *p_promptParent);

  QString currentNotebookId() const override;

  QString currentBufferPath() const override;

  QString currentBufferNotebookId() const override;

  QString currentBufferRelativePath() const override;

  QString selectedText() const override;

  int currentLine() const override;

  int currentColumn() const override;

  QString promptString(const QString &p_title, const QString &p_label, const QString &p_default,
                       bool p_password, bool &p_cancelled) const override;

  bool confirmNotebookTrust(const QString &p_name, const QString &p_rootFolder) const override;

private:
  static QString call(const StringProvider &p_provider);

  Providers m_providers;

  QWidget *m_promptParent = nullptr;
};
} // namespace vnotex

#endif // MAINWINDOWTASKCONTEXT_H
