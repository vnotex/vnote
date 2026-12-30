#include "addtodotaskscontroller.h"

#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QTextDocument>
#include <QUrl>

#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/markdowneditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notificationservice.h>
#include <core/sessionconfig.h>
#include <utils/markdownlinkrewriter.h>
#include <utils/pathutils.h>

#include "todoviewwindowcontroller.h"

using namespace vnotex;

AddTodoTasksController::AddTodoTasksController(ServiceLocator &p_services, QObject *p_parent)
    : QObject(p_parent), m_services(p_services) {}

AddTodoTasksController::~AddTodoTasksController() {
  ++m_generation;
  cancelPendingEdit();
}

void AddTodoTasksController::setDefaultNotebookPathForTest(const QString &p_path) {
  m_defaultNotebookPathForTest = p_path;
}

void AddTodoTasksController::setSourceFile(const QString &p_filePath, const QString &p_notebookId) {
  m_sourceFilePath = p_filePath;
  m_sourceNotebookId = p_notebookId;
}

QString AddTodoTasksController::buildSourceNote() const {
  if (!m_loaded || m_sourceFilePath.isEmpty()) {
    return {};
  }
  QString displayName = QFileInfo(m_sourceFilePath).fileName();
  if (displayName.isEmpty()) {
    return {};
  }
  displayName.replace(QLatin1Char('\\'), QLatin1String("\\\\"));
  displayName.replace(QLatin1Char('['), QLatin1String("\\["));
  displayName.replace(QLatin1Char(']'), QLatin1String("\\]"));
  displayName.replace(QLatin1Char('&'), QLatin1String("\\&"));

  const QUrl localUrl = QUrl::fromLocalFile(m_sourceFilePath);
  QString urlStr;
  const QString todoDir = QFileInfo(m_filePath).absolutePath();
  if (!m_node.notebookId.isEmpty() && m_node.notebookId == m_sourceNotebookId &&
      !todoDir.isEmpty()) {
    QString relative =
        QDir::fromNativeSeparators(PathUtils::relativePath(todoDir, m_sourceFilePath));
    if (!QDir::isAbsolutePath(relative)) {
      bool prependDot = false;
      if (auto *config = m_services.get<ConfigMgr2>()) {
        prependDot =
            config->getEditorConfig().getMarkdownEditorConfig().getPrependDotInRelativeLink();
      }
      if (prependDot && !relative.startsWith(QLatin1Char('.'))) {
        relative.prepend(QStringLiteral("./"));
      }
      urlStr = MarkdownLinkRewriter::encodePath(relative);
    }
  }
  if (urlStr.isEmpty()) {
    urlStr = localUrl.toString(QUrl::FullyEncoded);
    urlStr.replace(QLatin1Char('&'), QLatin1String("%26"));
    urlStr.replace(QLatin1Char('('), QLatin1String("%28"));
    urlStr.replace(QLatin1Char(')'), QLatin1String("%29"));
  }
  return tr("Source: [%1](%2)").arg(displayName, urlStr);
}

void AddTodoTasksController::cancelPendingEdit() {
  if (m_editToken != 0) {
    if (auto *buffers = m_services.get<BufferService>()) {
      buffers->cancelSearchReplacement(m_editToken);
    }
    m_editToken = 0;
  }
  m_submitting = false;
  m_pendingTaskKey.clear();
}

bool AddTodoTasksController::loadBackend(QString *p_error) {
  auto *config = m_services.get<ConfigMgr2>();
  auto *buffers = m_services.get<BufferService>();
  auto *notebooks = m_services.get<NotebookCoreService>();
  if (!config || !buffers || !notebooks) {
    if (p_error) {
      *p_error = tr("The TODO services are unavailable.");
    }
    return false;
  }

  const QString prevFilePath = m_filePath;
  const QString prevNotebookRoot = m_notebookRoot;
  ++m_generation;
  cancelPendingEdit();
  m_loaded = false;
  m_document = {};
  m_node = {};
  m_selectedListKey.clear();
  const QPointer<AddTodoTasksController> self(this);
  const auto generation = m_generation;
  QString path = config->getSessionConfig().getTodoStickerFilePath();
  QString error;
  if (path.isEmpty()) {
    path = TodoBackingFile::resolveDefault(
        m_services, m_defaultNotebookPathForTest, &error,
        [self, generation]() { return self && self->m_generation == generation; });
    if (!self || generation != m_generation) {
      return false;
    }
    const auto selected = config->getSessionConfig().getTodoStickerFilePath();
    if (!selected.isEmpty()) {
      path = selected;
    }
    if (path.isEmpty()) {
      if (p_error) {
        *p_error = error;
      }
      return false;
    }
  }

  NodeIdentifier node;
  QString canonical;
  TodoBackingFile::EnsureCallbacks callbacks;
  callbacks.m_onOwnershipResolved = [this](const NodeIdentifier &p_resolvedNode,
                                           const QString &p_notebookRoot) {
    m_node = p_resolvedNode;
    m_notebookRoot = p_notebookRoot;
  };
  callbacks.m_isStillValid = [self, generation]() {
    return self && self->m_generation == generation;
  };
  if (!TodoBackingFile::ensureBackingFile(m_services, path, &node, &canonical, &error, callbacks,
                                          prevNotebookRoot, prevFilePath)) {
    if (!self || generation != m_generation) {
      return false;
    }
    if (p_error) {
      *p_error = error;
    }
    return false;
  }
  if (!self || generation != m_generation) {
    return false;
  }

  QString source;
  bool readOnly = true;
  if (!buffers->readTextSnapshot(node, &source, &readOnly, &error)) {
    if (!self || generation != m_generation) {
      return false;
    }
    if (p_error) {
      *p_error = error.isEmpty()
                     ? tr("The TODO file is temporarily unavailable. Try again after the current "
                          "operation finishes.")
                     : error;
    }
    return false;
  }
  if (!self || generation != m_generation) {
    return false;
  }

  // Persist default selection after a real, authoritative read succeeds (including malformed docs).
  if (config->getSessionConfig().getTodoStickerFilePath().isEmpty()) {
    config->getSessionConfig().setTodoStickerFilePath(canonical);
    if (!self || generation != m_generation) {
      return false;
    }
  }

  const TodoDocument parsed = TodoDocument::parse(source);
  if (!parsed.isValid()) {
    if (p_error) {
      if (!parsed.m_diagnostics.isEmpty()) {
        const auto &diag = parsed.m_diagnostics.first();
        *p_error = tr("The TODO file has a syntax error (Line %1: %2).")
                       .arg(diag.m_line)
                       .arg(diag.m_message);
      } else {
        *p_error = tr("The TODO file is invalid.");
      }
    }
    return false;
  }

  if (readOnly || !QFileInfo(canonical).isWritable()) {
    if (p_error) {
      *p_error = tr("The TODO file is read-only: %1").arg(QDir::toNativeSeparators(canonical));
    }
    return false;
  }

  m_node = node;
  m_filePath = canonical;
  m_document = parsed;
  m_loaded = true;
  return true;
}

QString AddTodoTasksController::getSelectedListDisplayName() const {
  return TodoBackingFile::destinationDisplayName(m_document, m_selectedListKey);
}

QVector<TodoListDestination> AddTodoTasksController::getListDestinations() const {
  return TodoBackingFile::buildListDestinations(m_document, m_selectedListKey);
}

void AddTodoTasksController::setSelectedListKey(const QString &p_listKey) {
  m_selectedListKey = p_listKey;
}

void AddTodoTasksController::setDueDate(const QDate &p_dueDate) { m_dueDate = p_dueDate; }

bool AddTodoTasksController::submitTasks(const QStringList &p_titles, QString *p_error) {
  if (!m_loaded || m_submitting) {
    if (p_error) {
      *p_error = tr("The TODO target is not ready.");
    }
    return false;
  }
  auto *buffers = m_services.get<BufferService>();
  if (!buffers) {
    if (p_error) {
      *p_error = tr("The TODO services are unavailable.");
    }
    return false;
  }

  const QString sourceNote = buildSourceNote();
  QVector<TodoTaskFields> tasks;
  tasks.reserve(p_titles.size());
  for (const auto &rawTitle : p_titles) {
    const QString trimmed = rawTitle.trimmed();
    if (trimmed.isEmpty()) {
      continue;
    }
    TodoTaskFields fields;
    fields.m_title = trimmed;
    if (m_dueDate.isValid()) {
      fields.m_due = m_dueDate;
    }
    if (!sourceNote.isEmpty()) {
      fields.m_note = sourceNote;
    }
    tasks.append(std::move(fields));
  }
  if (tasks.isEmpty()) {
    if (p_error) {
      *p_error = tr("Enter at least one non-empty task.");
    }
    return false;
  }
  if (!m_selectedListKey.isEmpty() && !m_document.findList(m_selectedListKey)) {
    if (p_error) {
      *p_error = tr("Choose an existing destination list.");
    }
    return false;
  }

  const QString expected = m_document.m_source;
  const NodeIdentifier node = m_node;
  const QString listKey = m_selectedListKey;
  const auto generation = m_generation;
  const QPointer<AddTodoTasksController> self(this);
  auto *services = &m_services;

  m_submitting = true;
  m_pendingTaskKey.clear();
  const int token = buffers->editTextSnapshot(
      node, expected,
      [self, services, generation, listKey, tasks](const Buffer2 &p_buffer, const QString &p_source,
                                                   QString *p_replacement,
                                                   QString *p_transformError) {
        if (!self || self->m_generation != generation) {
          *p_transformError = tr("The TODO operation was cancelled.");
          return false;
        }
        const QString accepted = p_source;
        QTextDocument document;
        document.setPlainText(accepted);
        if (document.toPlainText() != accepted) {
          *p_transformError =
              tr("The TODO source cannot be edited without changing unrelated text.");
          return false;
        }
        TodoViewWindowController controller(*services, &document, p_buffer);
        controller.setEditable(true);
        QString rejection;
        QObject::connect(&controller, &TodoViewWindowController::operationRejected, &controller,
                         [&rejection](const QString &p_message) { rejection = p_message; });
        controller.setView(TodoViewKind::List, listKey);
        if (!controller.addTasks(listKey, tasks)) {
          *p_transformError = rejection.isEmpty() ? tr("The tasks could not be added.") : rejection;
          return false;
        }
        self->m_pendingTaskKey = controller.getSelectedItemKey();
        *p_replacement = document.toPlainText();
        return true;
      },
      [self, generation, node](bool p_saved, const QString &p_saveError) {
        if (!self || self->m_generation != generation) {
          return;
        }
        const QString pendingKey = self->m_pendingTaskKey;
        self->m_editToken = 0;
        self->m_submitting = false;
        self->m_pendingTaskKey.clear();
        bool installed = p_saved;
        if (!installed && !pendingKey.isEmpty()) {
          if (auto *bufSvc = self->m_services.get<BufferService>()) {
            QString afterSource;
            bool afterReadOnly = true;
            QString readErr;
            if (bufSvc->readTextSnapshot(node, &afterSource, &afterReadOnly, &readErr)) {
              const auto afterDoc = TodoDocument::parse(afterSource);
              installed = afterDoc.isValid() && afterDoc.findItem(pendingKey) != nullptr;
            }
          }
        }
        QString message = p_saveError;
        if (!p_saved && message.isEmpty()) {
          message = tr("The TODO change could not be saved.");
        }
        emit self->submitFinished(p_saved, installed, message);
      });

  if (token == 0) {
    m_submitting = false;
    if (p_error) {
      *p_error = tr("The TODO file is busy or unavailable. Try again.");
    }
    return false;
  }
  if (self && generation == m_generation && m_submitting) {
    m_editToken = token;
  }
  return true;
}
