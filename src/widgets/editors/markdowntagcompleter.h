#ifndef MARKDOWNTAGCOMPLETER_H
#define MARKDOWNTAGCOMPLETER_H

#include <QObject>
#include <QTimer>

namespace vnotex {
class MarkdownEditor;
class ServiceLocator;

// Watches one Markdown buffer for tag input. VTextEditor owns the shared popup.
class MarkdownTagCompleter final : public QObject {
public:
  MarkdownTagCompleter(ServiceLocator &p_services, MarkdownEditor *p_editor,
                       const QString &p_notebookId);

protected:
  bool eventFilter(QObject *p_object, QEvent *p_event) override;

private:
  void contentsChanged(int p_position, int p_removed, int p_added);
  void suggest();
  void cancel();

  ServiceLocator &m_services;
  MarkdownEditor *m_editor;
  const QString m_notebookId;
  QTimer m_retry;
  bool m_bundled = false;
  int m_inputPosition = -1;
  int m_commitLength = 0;
  int m_end = -1;
};
} // namespace vnotex

#endif // MARKDOWNTAGCOMPLETER_H
