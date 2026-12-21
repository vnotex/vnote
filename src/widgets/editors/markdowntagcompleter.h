#ifndef MARKDOWNTAGCOMPLETER_H
#define MARKDOWNTAGCOMPLETER_H

#include <QCompleter>
#include <QTimer>

class QStringListModel;

namespace vnotex {
class MarkdownEditor;
class ServiceLocator;

// Bound to one note; refresh the candidate snapshot when a new hashtag starts.
class MarkdownTagCompleter final : public QCompleter {
public:
  MarkdownTagCompleter(ServiceLocator &p_services, MarkdownEditor *p_editor,
                       const QString &p_notebookId);

protected:
  bool eventFilter(QObject *p_object, QEvent *p_event) override;

private:
  void contentsChanged(int p_position, int p_removed, int p_added);
  void suggest();
  void filter(const QString &p_prefix);
  void insertTag(const QString &p_tag);
  void cancel();
  bool canComplete() const;

  ServiceLocator &m_services;
  MarkdownEditor *m_editor;
  const QString m_notebookId;
  QStringListModel *m_names;
  QTimer m_retry;
  bool m_bundled = false;
  int m_inputPosition = -1;
  int m_commitLength = 0;
  int m_end = -1;
  int m_start = -1;
};
} // namespace vnotex

#endif // MARKDOWNTAGCOMPLETER_H
