#include "findunitedentry.h"

#include <QCommandLineOption>
#include <QDebug>
#include <QFileInfo>
#include <QLabel>
#include <QScopeGuard>
#include <QTimer>
#include <QTreeWidgetItem>

#include "entrywidgetfactory.h"
#include "unitedentryhelper.h"
#include "unitedentrymgr.h"
#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/fileopensettings.h>
#include <core/global.h>
#include <core/nodeidentifier.h>
#include <core/searchresulttypes.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <gui/services/themeservice.h>
#include <models/searchresultmodel.h>
#include <utils/processutils.h>
#include <widgets/treewidget.h>

using namespace vnotex;

FindUnitedEntry::FindUnitedEntry(ServiceLocator &p_services, UnitedEntryMgr *p_mgr,
                                 QObject *p_parent)
    : IUnitedEntry("find", tr("Search for files in notebooks"), p_mgr, p_parent),
      m_services(p_services), m_helper(p_services.get<ThemeService>()) {
  m_processTimer = new QTimer(this);
  m_processTimer->setSingleShot(true);
  m_processTimer->setInterval(500);
  connect(m_processTimer, &QTimer::timeout, this, &FindUnitedEntry::doProcessInternal);

  auto *themeService = m_services.get<ThemeService>();
  connect(themeService, &ThemeService::themeChanged, this, [this]() { m_helper.refreshIcons(); });
}

void FindUnitedEntry::initOnFirstProcess() {
  m_parser.setApplicationDescription(
      tr("Search for files in notebooks with advanced options for scope, object and so on."));

  m_parser.addPositionalArgument("keywords", tr("Keywords to search for."));

  QCommandLineOption scopeOpt(
      {"s", "scope"}, tr("Search scope. Possible values: buffer/folder/notebook/all_notebook."),
      tr("search_scope"), "notebook");
  m_parser.addOption(scopeOpt);

  QCommandLineOption objectOpt({"b", "object"},
                               tr("Search objects. Possible values: name/content/tag/path."),
                               tr("search_objects"));
  objectOpt.setDefaultValues({"name", "content"});
  m_parser.addOption(objectOpt);

  QCommandLineOption patternOpt({"p", "pattern"}, tr("Wildcard pattern of files to search."),
                                tr("file_pattern"));
  m_parser.addOption(patternOpt);

  m_parser.addOption(QCommandLineOption({"c", "case-sensitive"}, tr("Search in case sensitive.")));
  m_parser.addOption(
      QCommandLineOption({"r", "regular-expression"}, tr("Search by regular expression.")));

  m_searchController = new SearchController(m_services, this);
  m_resultModel = new SearchResultModel(this);
  m_searchController->setModel(m_resultModel);

  connect(m_searchController, &SearchController::searchStarted, this,
          [this]() { m_searchActive = true; });
  connect(m_searchController, &SearchController::searchFinished, this,
          [this](int p_totalMatches, bool p_truncated, int p_encryptedSkippedCount) {
            m_searchActive = false;
            populateResultTree();
            auto *configMgr = m_services.get<ConfigMgr2>();
            const int maxResults = configMgr ? configMgr->getCoreConfig().getSearchMaxResults() : 0;
            // SearchService clears m_truncated for file/tag searches by policy, so reaching the
            // configured cap also indicates that results may be truncated.
            const bool truncated = p_truncated || (maxResults > 0 && p_totalMatches >= maxResults);
            if (truncated) {
              auto *item = new QTreeWidgetItem(m_resultTree.data());
              const QString msg =
                  maxResults > 0 ? tr("Results truncated at maximum limit (%1)").arg(maxResults)
                                 : tr("Results truncated at maximum limit");
              item->setText(0, msg);
              item->setFlags(Qt::ItemIsEnabled);
            }
            if (p_encryptedSkippedCount > 0) {
              auto *item = new QTreeWidgetItem(m_resultTree.data());
              item->setText(0, tr("%n protected note(s) excluded from content search", "",
                                  p_encryptedSkippedCount));
              item->setFlags(Qt::ItemIsEnabled);
            }
            finish();
          });
  connect(m_searchController, &SearchController::searchFailed, this,
          [this](const QString &p_errorMessage) {
            m_searchActive = false;
            m_hasLastSearchParams = false;
            showMessageInResultTree(tr("Error: %1").arg(p_errorMessage));
            finish();
          });
  connect(m_searchController, &SearchController::searchCancelled, this, [this]() {
    m_searchActive = false;
    m_hasLastSearchParams = false;
    finish();
  });
}

FindUnitedEntry::SearchParams
FindUnitedEntry::mapArgsToSearchParams(const QCommandLineParser &p_parser) {
  SearchParams params;
  params.keyword = p_parser.positionalArguments().join(QLatin1Char(' ')).trimmed();
  params.caseSensitive = p_parser.isSet(QStringLiteral("c"));
  params.useRegex = p_parser.isSet(QStringLiteral("r"));
  params.filePattern = p_parser.value(QStringLiteral("p")).trimmed();

  const auto scopeStr = p_parser.value(QStringLiteral("s"));
  if (scopeStr == QStringLiteral("buffer")) {
    params.scope = SearchController::Buffers;
  } else if (scopeStr == QStringLiteral("folder")) {
    params.scope = SearchController::CurrentFolder;
  } else if (scopeStr == QStringLiteral("all_notebook")) {
    params.scope = SearchController::AllNotebooks;
  } else {
    params.scope = SearchController::CurrentNotebook;
  }

  bool hasContent = false;
  bool hasTag = false;
  bool hasName = false;
  bool hasPath = false;
  const auto objectStrs = p_parser.values(QStringLiteral("b"));
  for (const auto &str : objectStrs) {
    if (str == QStringLiteral("content")) {
      hasContent = true;
    } else if (str == QStringLiteral("tag")) {
      hasTag = true;
    } else if (str == QStringLiteral("name")) {
      hasName = true;
    } else if (str == QStringLiteral("path")) {
      hasPath = true;
    }
  }

  if (hasContent) {
    params.searchMode = SearchController::ContentSearch;
  } else if (hasName || hasPath || objectStrs.size() > 1) {
    params.searchMode = SearchController::FileNameSearch;
    params.fileSearchOptions.includeFolders = false;
    if (hasName && !hasPath) {
      params.fileSearchOptions.matchTarget = SearchController::MatchName;
    } else if (hasPath && !hasName) {
      params.fileSearchOptions.matchTarget = SearchController::MatchPath;
    } else {
      params.fileSearchOptions.matchTarget = SearchController::MatchNameAndPath;
    }
  } else if (hasTag) {
    params.searchMode = SearchController::TagSearch;
  }

  return params;
}

void FindUnitedEntry::processInternal(
    const QString &p_args,
    const std::function<void(const QSharedPointer<QWidget> &)> &p_popupWidgetFunc) {
  m_processTimer->stop();

  Q_ASSERT(!isOngoing());

  setOngoing(true);

  auto args = ProcessUtils::parseCombinedArgString(p_args);
  args.prepend(name());
  const bool ret = m_parser.parse(args);
  if (!ret) {
    auto label = EntryWidgetFactory::createLabel(m_parser.errorText());
    p_popupWidgetFunc(label);
    finish();
    return;
  }

  const auto params = mapArgsToSearchParams(m_parser);
  const bool allowEmptyKeyword =
      isListAll() && params.searchMode != SearchController::ContentSearch;
  if (params.keyword.isEmpty() && !allowEmptyKeyword) {
    auto label = EntryWidgetFactory::createLabel(getHelpText());
    p_popupWidgetFunc(label);
    finish();
    return;
  }

  const bool sameSearch =
      !params.keyword.isEmpty() && m_hasLastSearchParams &&
      m_lastSearchParams.keyword == params.keyword && m_lastSearchParams.scope == params.scope &&
      m_lastSearchParams.searchMode == params.searchMode &&
      m_lastSearchParams.caseSensitive == params.caseSensitive &&
      m_lastSearchParams.useRegex == params.useRegex &&
      m_lastSearchParams.filePattern == params.filePattern &&
      m_lastSearchParams.fileSearchOptions.includeFolders ==
          params.fileSearchOptions.includeFolders &&
      m_lastSearchParams.fileSearchOptions.matchTarget == params.fileSearchOptions.matchTarget;
  if (sameSearch && m_resultTree) {
    p_popupWidgetFunc(m_resultTree);
    finish();
    return;
  }

  m_lastSearchParams = params;
  m_hasLastSearchParams = true;

  prepareResultTree();
  p_popupWidgetFunc(m_resultTree);
  m_processTimer->start();
}

QString FindUnitedEntry::getHelpText() const {
  auto text = m_parser.helpText();
  return text.mid(text.indexOf('\n') + 1);
}

void FindUnitedEntry::prepareResultTree() {
  if (!m_resultTree) {
    m_resultTree = EntryWidgetFactory::createTreeWidget(1);
    connect(m_resultTree.data(), &QTreeWidget::itemActivated, this,
            &FindUnitedEntry::handleItemActivated);
  }

  m_resultTree->clear();
}

void FindUnitedEntry::populateResultTree() {
  prepareResultTree();

  const bool prevUpdatesEnabled = m_resultTree->updatesEnabled();
  const bool prevAnimated = m_resultTree->isAnimated();
  m_resultTree->setUpdatesEnabled(false);
  m_resultTree->setAnimated(false);
  const auto restoreTree = qScopeGuard([this, prevUpdatesEnabled, prevAnimated]() {
    m_resultTree->setAnimated(prevAnimated);
    m_resultTree->setUpdatesEnabled(prevUpdatesEnabled);
  });
  const int topLevelRows = m_resultModel ? m_resultModel->rowCount() : 0;
  for (int i = 0; i < topLevelRows; ++i) {
    const QModelIndex fileIdx = m_resultModel->index(i, 0);
    if (!fileIdx.isValid() || fileIdx.internalId() != 0) {
      continue;
    }

    const QString relativePath = m_resultModel->data(fileIdx, Qt::ToolTipRole).toString();
    const NodeIdentifier nodeId =
        qvariant_cast<NodeIdentifier>(m_resultModel->data(fileIdx, SearchResultModel::NodeIdRole));
    const QString absolutePath =
        m_resultModel->data(fileIdx, SearchResultModel::AbsolutePathRole).toString();

    UnitedEntryHelper::ItemType itemType = UnitedEntryHelper::File;
    if ((!absolutePath.isEmpty() && QFileInfo(absolutePath).isDir()) ||
        relativePath.endsWith(QLatin1Char('/'))) {
      itemType = UnitedEntryHelper::Folder;
    }

    auto *item = new QTreeWidgetItem(m_resultTree.data());
    item->setText(0, relativePath);
    item->setToolTip(0, relativePath);
    item->setIcon(0, m_helper.itemIcon(itemType));
    item->setData(0, Qt::UserRole, QVariant::fromValue(nodeId));

    const int childRows = m_resultModel->rowCount(fileIdx);
    for (int j = 0; j < childRows; ++j) {
      const QModelIndex lineIdx = m_resultModel->index(j, 0, fileIdx);
      if (!lineIdx.isValid() || lineIdx.internalId() == 0) {
        continue;
      }

      QString lineText = m_resultModel->data(lineIdx, Qt::DisplayRole).toString();
      const auto matchSegments = m_resultModel->data(lineIdx, SearchResultModel::SegmentsRole)
                                     .value<QVector<SearchMatchSegment>>();
      const int lineNumber =
          m_resultModel->data(lineIdx, SearchResultModel::LineNumberRole).toInt();

      int textLength = lineText.size();
      if (textLength > 500) {
        textLength = 500;
        lineText = lineText.left(500);
      }

      QList<Segment> segments;
      for (const SearchMatchSegment &seg : matchSegments) {
        if (seg.m_columnEnd > seg.m_columnStart && seg.m_columnStart >= 0 &&
            seg.m_columnStart < textLength) {
          segments.append(
              Segment(seg.m_columnStart, qMin(seg.m_columnEnd, textLength) - seg.m_columnStart));
        }
      }

      auto *subItem = new QTreeWidgetItem(item);
      subItem->setText(0, lineText);
      subItem->setData(0, Qt::UserRole, lineNumber);
      if (!segments.isEmpty()) {
        subItem->setData(0, HighlightsRole, QVariant::fromValue(segments));
      }
    }

    if (m_mgr->getExpandAllEnabled()) {
      item->setExpanded(true);
    }
  }

  if (m_resultTree->topLevelItemCount() > 0) {
    m_resultTree->setCurrentItem(m_resultTree->topLevelItem(0));
  }
}

void FindUnitedEntry::showMessageInResultTree(const QString &p_message) {
  prepareResultTree();

  auto *item = new QTreeWidgetItem(m_resultTree.data());
  item->setText(0, p_message);
  m_resultTree->setCurrentItem(item);
}

void FindUnitedEntry::doProcessInternal() {
  if (isAskedToStop()) {
    m_hasLastSearchParams = false;
    finish();
    return;
  }

  if (!m_searchController) {
    m_hasLastSearchParams = false;
    finish();
    return;
  }

  m_searchController->setCurrentNotebookId(m_mgr->currentNotebookId());
  m_searchController->setCurrentFolderId(m_mgr->currentFolderId());
  m_searchActive = true;
  m_searchController->search(m_lastSearchParams.keyword, m_lastSearchParams.scope,
                             m_lastSearchParams.searchMode, m_lastSearchParams.caseSensitive,
                             m_lastSearchParams.useRegex, m_lastSearchParams.filePattern,
                             m_lastSearchParams.fileSearchOptions);
}

void FindUnitedEntry::stop() {
  IUnitedEntry::stop();

  if (m_processTimer->isActive()) {
    m_processTimer->stop();
    m_hasLastSearchParams = false;
    finish();
    return;
  }

  if (m_searchActive && m_searchController) {
    m_searchController->cancel();
    return;
  }

  finish();
}

void FindUnitedEntry::finish() {
  setOngoing(false);
  emit finished();
}

QSharedPointer<QWidget> FindUnitedEntry::currentPopupWidget() const { return m_resultTree; }

void FindUnitedEntry::handleItemActivated(QTreeWidgetItem *p_item, int p_column) {
  Q_UNUSED(p_column);

  if (!p_item) {
    return;
  }

  NodeIdentifier nodeId;
  int lineNumber = -1;
  auto *parentItem = p_item->parent();
  if (parentItem) {
    nodeId = qvariant_cast<NodeIdentifier>(parentItem->data(0, Qt::UserRole));
    lineNumber = p_item->data(0, Qt::UserRole).toInt();
  } else {
    nodeId = qvariant_cast<NodeIdentifier>(p_item->data(0, Qt::UserRole));
    if (p_item->childCount() > 0) {
      lineNumber = p_item->child(0)->data(0, Qt::UserRole).toInt();
    }
  }

  if (!nodeId.isValid()) {
    return;
  }

  FileOpenSettings settings;
  if (lineNumber > -1) {
    settings.m_lineNumber = lineNumber;
  }

  if (m_lastSearchParams.searchMode == SearchController::ContentSearch &&
      !m_lastSearchParams.keyword.isEmpty()) {
    settings.m_searchHighlight.m_patterns = QStringList{m_lastSearchParams.keyword};
    settings.m_searchHighlight.m_options = FindNone;
    if (m_lastSearchParams.caseSensitive) {
      settings.m_searchHighlight.m_options |= CaseSensitive;
    }
    if (m_lastSearchParams.useRegex) {
      settings.m_searchHighlight.m_options |= RegularExpression;
    }
    settings.m_searchHighlight.m_currentMatchLine = lineNumber;
    settings.m_searchHighlight.m_isValid = true;
  }

  auto *bufferSvc = m_services.get<BufferService>();
  if (bufferSvc) {
    bufferSvc->openBuffer(nodeId, settings);
  }

  emit itemActivated(true, false);
}
