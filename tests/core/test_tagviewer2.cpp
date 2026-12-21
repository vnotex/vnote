#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include <core/global.h>
#include <core/nodeidentifier.h>
#include <core/servicelocator.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/tagcoreservice.h>
#include <core/services/tagservice.h>
#include <temp_dir_fixture.h>
#include <widgets/tagviewer2.h>

#include <vxcore/vxcore.h>

using namespace vnotex;

namespace tests {

class TestTagViewer2 : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();
  void cleanup();

  // Construction.
  void testConstruction();

  // setNodeId / tag population.
  void testSetNodeIdBundledNotebook();
  void testSetNodeIdRawNotebook();
  void testTagListPopulation();
  void testCurrentFileTagsSelected();
  void testEmptyTagList();

  // Tag support.
  void testIsTagSupportedBundled();
  void testIsTagSupportedRaw();

  // Toggle selection.
  void testToggleSelection();

  // Search / filter.
  void testSearchFilter();
  void testSearchClear();

  // Save.
  void testSaveNoChanges();
  void testSaveWithChanges();

  // Inline create / select.
  void testInlineCreateTag();
  void testInlineCreateTagPath();
  void testInlineSelectExistingTag();

  // Multi-node tri-state.
  void testMultiNodeAllTagSelected();
  void testMultiNodePartialState();
  void testPartialClickAddsToAll();
  void testAllClickRemovesFromAll();
  void testUntouchedPartialTagStaysOutOfBothDeltas();
  void testTooltipShowsManualCoverage();
  void testUnreadableTargetIsExcludedFromTriState();
  void testSaveRefusesMultiNodeSelection();
  void testReturnOnListTogglesExactlyOnce();
  void testMarkdownAndManualSources();
  void testMixedBatchCoverage();
  void testDiscoveredLeafPath();
  void testUnconfiguredBatchAssignment();

private:
  // Find the item carrying p_tag, or nullptr.
  QListWidgetItem *itemForTag(TagViewer2 *p_viewer, const QString &p_tag) const;
  // Helper to create a bundled test notebook and return its ID.
  QString createTestNotebook(const QString &p_path);

  // Helper to create a raw test notebook and return its ID.
  QString createRawTestNotebook(const QString &p_path);

  // Retrieve the internal QListWidget from TagViewer2.
  QListWidget *tagList(TagViewer2 *p_viewer) const;

  // Retrieve the internal QLineEdit from TagViewer2.
  QLineEdit *searchEdit(TagViewer2 *p_viewer) const;

  VxCoreContextHandle m_context = nullptr;
  NotebookCoreService *m_notebookService = nullptr;
  TagCoreService *m_tagCoreService = nullptr;
  HookManager *m_hookMgr = nullptr;
  TagService *m_tagService = nullptr;
  ServiceLocator m_serviceLocator;
  TempDirFixture m_tempDir;
};

void TestTagViewer2::initTestCase() {
  QVERIFY(m_tempDir.isValid());

  // Enable test mode to use isolated temp directories instead of real AppData.
  vxcore_set_test_mode(1);

  // Initialize VxCore context.
  QString configJson = "{}";
  VxCoreError err = vxcore_context_create(configJson.toUtf8().constData(), &m_context);
  QCOMPARE(err, VXCORE_OK);
  QVERIFY(m_context != nullptr);

  // Create services.
  m_notebookService = new NotebookCoreService(m_context, this);
  QVERIFY(m_notebookService != nullptr);

  m_tagCoreService = new TagCoreService(m_context, this);
  QVERIFY(m_tagCoreService != nullptr);

  m_hookMgr = new HookManager(this);
  m_tagService = new TagService(m_context, m_hookMgr, this);
  QVERIFY(m_tagService != nullptr);

  // Register services in ServiceLocator.
  m_serviceLocator.registerService<NotebookCoreService>(m_notebookService);
  m_serviceLocator.registerService<TagCoreService>(m_tagCoreService);
  m_serviceLocator.registerService<TagService>(m_tagService);
  m_serviceLocator.registerService<HookManager>(m_hookMgr);
  // ThemeService NOT registered — TagViewer2 handles null gracefully (icons will be empty).
}

void TestTagViewer2::cleanupTestCase() {
  delete m_tagService;
  m_tagService = nullptr;

  delete m_hookMgr;
  m_hookMgr = nullptr;

  delete m_tagCoreService;
  m_tagCoreService = nullptr;

  delete m_notebookService;
  m_notebookService = nullptr;

  if (m_context) {
    vxcore_context_destroy(m_context);
    m_context = nullptr;
  }
}

void TestTagViewer2::cleanup() {
  // Close all notebooks after each test.
  QJsonArray notebooks = m_notebookService->listNotebooks();
  for (const auto &notebookVal : notebooks) {
    QJsonObject notebook = notebookVal.toObject();
    QString id = notebook["id"].toString();
    if (!id.isEmpty()) {
      m_notebookService->closeNotebook(id);
    }
  }
}

QString TestTagViewer2::createTestNotebook(const QString &p_path) {
  QString configJson = R"({
    "name": "TagViewer Test Notebook",
    "description": "Test notebook for TagViewer2 tests",
    "version": "1"
  })";
  return m_notebookService->createNotebook(p_path, configJson, NotebookType::Bundled);
}

QString TestTagViewer2::createRawTestNotebook(const QString &p_path) {
  QString configJson = R"({
    "name": "Raw Test Notebook",
    "description": "Raw notebook for TagViewer2 tests",
    "version": "1"
  })";
  return m_notebookService->createNotebook(p_path, configJson, NotebookType::Raw);
}

QListWidget *TestTagViewer2::tagList(TagViewer2 *p_viewer) const {
  auto lists = p_viewer->findChildren<QListWidget *>();
  if (lists.isEmpty())
    return nullptr;
  // A cold notebook can require multiple owner-thread index steps.
  if (!QTest::qWaitFor([&] { return lists.first()->isEnabled(); })) {
    QTest::qFail("Timed out loading tag sources", __FILE__, __LINE__);
  }
  return lists.first();
}

QLineEdit *TestTagViewer2::searchEdit(TagViewer2 *p_viewer) const {
  auto edits = p_viewer->findChildren<QLineEdit *>();
  return edits.isEmpty() ? nullptr : edits.first();
}

// ===== Construction =====

void TestTagViewer2::testConstruction() {
  TagViewer2 viewer(m_serviceLocator);
  QVERIFY(tagList(&viewer) != nullptr);
  QVERIFY(searchEdit(&viewer) != nullptr);
  QCOMPARE(tagList(&viewer)->count(), 0);
}

// ===== setNodeId / tag population =====

void TestTagViewer2::testSetNodeIdBundledNotebook() {
  QString nbPath = m_tempDir.filePath("tv2_bundled_nb");
  QString nbId = createTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  // Create a file and some tags.
  QString fileId = m_notebookService->createFile(nbId, "", "test.md");
  QVERIFY(!fileId.isEmpty());
  QVERIFY(m_tagCoreService->createTag(nbId, "alpha"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "test.md", "alpha"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "test.md";
  viewer.setNodeId(nodeId);

  QVERIFY(tagList(&viewer)->count() > 0);
}

void TestTagViewer2::testSetNodeIdRawNotebook() {
  QString nbPath = m_tempDir.filePath("tv2_raw_nb");
  QString nbId = createRawTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "";

  // isTagSupported should be false for raw notebooks.
  viewer.setNodeId(nodeId);
  QVERIFY(!viewer.isTagSupported());
}

void TestTagViewer2::testTagListPopulation() {
  QString nbPath = m_tempDir.filePath("tv2_taglist_nb");
  QString nbId = createTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  // Create a file and 3 tags.
  m_notebookService->createFile(nbId, "", "note.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "tag1"));
  QVERIFY(m_tagCoreService->createTag(nbId, "tag2"));
  QVERIFY(m_tagCoreService->createTag(nbId, "tag3"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "note.md";
  viewer.setNodeId(nodeId);

  auto *list = tagList(&viewer);
  QVERIFY(list != nullptr);
  QCOMPARE(list->count(), 3);

  // Verify all 3 tags are present (check via Qt::UserRole data).
  QSet<QString> foundTags;
  for (int i = 0; i < list->count(); ++i) {
    foundTags.insert(list->item(i)->data(Qt::UserRole).toString());
  }
  QVERIFY(foundTags.contains("tag1"));
  QVERIFY(foundTags.contains("tag2"));
  QVERIFY(foundTags.contains("tag3"));
}

void TestTagViewer2::testCurrentFileTagsSelected() {
  QString nbPath = m_tempDir.filePath("tv2_selected_nb");
  QString nbId = createTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  // Create file and tags, tag the file with "tag1".
  m_notebookService->createFile(nbId, "", "tagged.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "tag1"));
  QVERIFY(m_tagCoreService->createTag(nbId, "tag2"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "tagged.md", "tag1"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "tagged.md";
  viewer.setNodeId(nodeId);

  auto *list = tagList(&viewer);
  QVERIFY(list != nullptr);

  // Find tag1 and tag2 items, check their UserRole2 selected state.
  bool foundTag1Selected = false;
  bool foundTag2NotSelected = false;
  for (int i = 0; i < list->count(); ++i) {
    auto *item = list->item(i);
    QString tag = item->data(Qt::UserRole).toString();
    bool selected = item->data(UserRole2).toBool();
    if (tag == "tag1" && selected) {
      foundTag1Selected = true;
    }
    if (tag == "tag2" && !selected) {
      foundTag2NotSelected = true;
    }
  }
  QVERIFY(foundTag1Selected);
  QVERIFY(foundTag2NotSelected);
}

void TestTagViewer2::testEmptyTagList() {
  QString nbPath = m_tempDir.filePath("tv2_empty_nb");
  QString nbId = createTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  // Create file but no tags.
  m_notebookService->createFile(nbId, "", "empty.md");

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "empty.md";
  viewer.setNodeId(nodeId);

  QCOMPARE(tagList(&viewer)->count(), 0);
}

// ===== Tag support =====

void TestTagViewer2::testIsTagSupportedBundled() {
  QString nbPath = m_tempDir.filePath("tv2_support_bundled_nb");
  QString nbId = createTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "file.md");

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "file.md";
  viewer.setNodeId(nodeId);

  QVERIFY(viewer.isTagSupported());
}

void TestTagViewer2::testIsTagSupportedRaw() {
  QString nbPath = m_tempDir.filePath("tv2_support_raw_nb");
  QString nbId = createRawTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "";
  viewer.setNodeId(nodeId);

  QVERIFY(!viewer.isTagSupported());
}

// ===== Toggle selection =====

void TestTagViewer2::testToggleSelection() {
  QString nbPath = m_tempDir.filePath("tv2_toggle_nb");
  QString nbId = createTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "toggle.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "toggler"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "toggle.md";
  viewer.setNodeId(nodeId);

  auto *list = tagList(&viewer);
  QVERIFY(list != nullptr);
  QVERIFY(list->count() > 0);

  auto *item = list->item(0);
  bool wasSel = item->data(UserRole2).toBool();
  QVERIFY(!wasSel); // "toggler" not selected initially.

  // Simulate click to toggle.
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                    list->visualItemRect(item).center());

  bool nowSel = item->data(UserRole2).toBool();
  QVERIFY(nowSel); // Should now be selected.

  // Toggle again.
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                    list->visualItemRect(item).center());
  QVERIFY(!item->data(UserRole2).toBool());
}

// ===== Search / filter =====

void TestTagViewer2::testSearchFilter() {
  QString nbPath = m_tempDir.filePath("tv2_filter_nb");
  QString nbId = createTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "filter.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "apple"));
  QVERIFY(m_tagCoreService->createTag(nbId, "banana"));
  QVERIFY(m_tagCoreService->createTag(nbId, "cherry"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "filter.md";
  viewer.setNodeId(nodeId);

  auto *list = tagList(&viewer);
  auto *search = searchEdit(&viewer);
  QVERIFY(list != nullptr);
  QVERIFY(search != nullptr);
  QCOMPARE(list->count(), 3);

  // Type search text — only "apple" should match.
  QTest::keyClicks(search, "app");

  int visibleCount = 0;
  for (int i = 0; i < list->count(); ++i) {
    if (!list->item(i)->isHidden()) {
      ++visibleCount;
    }
  }
  QCOMPARE(visibleCount, 1);
}

void TestTagViewer2::testSearchClear() {
  QString nbPath = m_tempDir.filePath("tv2_clear_nb");
  QString nbId = createTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "clear.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "dog"));
  QVERIFY(m_tagCoreService->createTag(nbId, "cat"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "clear.md";
  viewer.setNodeId(nodeId);

  auto *search = searchEdit(&viewer);
  auto *list = tagList(&viewer);

  // Filter.
  QTest::keyClicks(search, "dog");
  // Clear.
  search->clear();

  // All items should be visible again.
  int visibleCount = 0;
  for (int i = 0; i < list->count(); ++i) {
    if (!list->item(i)->isHidden()) {
      ++visibleCount;
    }
  }
  QCOMPARE(visibleCount, 2);
}

// ===== Save =====

void TestTagViewer2::testSaveNoChanges() {
  QString nbPath = m_tempDir.filePath("tv2_save_nochange_nb");
  QString nbId = createTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "nochange.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "stable"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "nochange.md", "stable"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "nochange.md";
  viewer.setNodeId(nodeId);

  // Save without changes.
  QVERIFY(viewer.save());
}

void TestTagViewer2::testSaveWithChanges() {
  QString nbPath = m_tempDir.filePath("tv2_save_change_nb");
  QString nbId = createTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "change.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "newtag"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "change.md";
  viewer.setNodeId(nodeId);

  auto *list = tagList(&viewer);
  QVERIFY(list != nullptr);
  QVERIFY(list->count() > 0);

  // Toggle "newtag" on.
  auto *item = list->item(0);
  QVERIFY(!item->data(UserRole2).toBool());
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                    list->visualItemRect(item).center());
  QVERIFY(item->data(UserRole2).toBool());

  // Save.
  QVERIFY(viewer.save());

  // Verify via getFileInfo.
  auto fileInfo = m_notebookService->getFileInfo(nbId, "change.md");
  auto tagsArray = fileInfo.value("tags").toArray();
  QSet<QString> savedTags;
  for (const auto &t : tagsArray) {
    savedTags.insert(t.toString());
  }
  QVERIFY(savedTags.contains("newtag"));
}

// ===== Inline create / select =====

void TestTagViewer2::testInlineCreateTag() {
  QString nbPath = m_tempDir.filePath("tv2_inline_create_nb");
  QString nbId = createTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "inline.md");

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "inline.md";
  viewer.setNodeId(nodeId);

  auto *list = tagList(&viewer);
  auto *search = searchEdit(&viewer);
  QCOMPARE(list->count(), 0);

  // Type a new tag name and press Enter.
  QTest::keyClicks(search, "brandnew");
  QTest::keyClick(search, Qt::Key_Return);

  // Tag should be created and added to the list with selected state.
  QCOMPARE(list->count(), 1);
  auto *item = list->item(0);
  QCOMPARE(item->data(Qt::UserRole).toString(), QStringLiteral("brandnew"));
  QVERIFY(item->data(UserRole2).toBool());

  // Search edit should be cleared after Return.
  QVERIFY(search->text().isEmpty());

  // Verify tag was actually created in the service.
  const auto tags = m_tagCoreService->listTags(nbId);
  bool found = false;
  for (const auto &tag : tags) {
    if (tag.m_name == "brandnew") {
      found = true;
      break;
    }
  }
  QVERIFY(found);
}

void TestTagViewer2::testInlineCreateTagPath() {
  QString nbPath = m_tempDir.filePath("tv2_inline_path_nb");
  QString nbId = createTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "pathtest.md");

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "pathtest.md";
  viewer.setNodeId(nodeId);

  auto *list = tagList(&viewer);
  auto *search = searchEdit(&viewer);
  QCOMPARE(list->count(), 0);

  // Type a hierarchical tag path and press Enter.
  QTest::keyClicks(search, "programming/python");
  QTest::keyClick(search, Qt::Key_Return);

  // Only the leaf name should appear in the list.
  QCOMPARE(list->count(), 1);
  auto *item = list->item(0);
  QCOMPARE(item->data(Qt::UserRole).toString(), QStringLiteral("python"));
  QVERIFY(item->data(UserRole2).toBool());

  // Search edit should be cleared after Return.
  QVERIFY(search->text().isEmpty());

  // Verify both parent and leaf tags were created in the service.
  const auto tags = m_tagCoreService->listTags(nbId);
  bool foundProgramming = false;
  bool foundPython = false;
  QString pythonParent;
  for (const auto &tag : tags) {
    const auto &name = tag.m_name;
    if (name == "programming") {
      foundProgramming = true;
    } else if (name == "python") {
      foundPython = true;
      pythonParent = tag.m_parent;
    }
  }
  QVERIFY(foundProgramming);
  QVERIFY(foundPython);
  QCOMPARE(pythonParent, QStringLiteral("programming"));

  // The parent exists even though only the leaf was shown after creation.
  QTest::keyClicks(search, "programming");
  QTest::keyClick(search, Qt::Key_Return);
  QCOMPARE(viewer.addedTags(), (QSet<QString>{"programming", "python"}));
  QVERIFY(viewer.save());
  const auto saved = m_notebookService->getFileInfo(nbId, "pathtest.md").value("tags").toArray();
  QVERIFY(saved.contains("programming") && saved.contains("python"));
}

void TestTagViewer2::testInlineSelectExistingTag() {
  QString nbPath = m_tempDir.filePath("tv2_inline_select_nb");
  QString nbId = createTestNotebook(nbPath);
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "select.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "existing"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier nodeId;
  nodeId.notebookId = nbId;
  nodeId.relativePath = "select.md";
  viewer.setNodeId(nodeId);

  auto *list = tagList(&viewer);
  auto *search = searchEdit(&viewer);
  QCOMPARE(list->count(), 1);

  // Verify tag not selected initially.
  QVERIFY(!list->item(0)->data(UserRole2).toBool());

  // Type exact tag name and press Enter — should select it, not create a new one.
  QTest::keyClicks(search, "existing");
  QTest::keyClick(search, Qt::Key_Return);

  // Still only 1 item (no duplicate created).
  QCOMPARE(list->count(), 1);
  // It should now be selected.
  QVERIFY(list->item(0)->data(UserRole2).toBool());
  // Search cleared.
  QVERIFY(search->text().isEmpty());
}
// ===== Multi-node tri-state =====

QListWidgetItem *TestTagViewer2::itemForTag(TagViewer2 *p_viewer, const QString &p_tag) const {
  auto *list = tagList(p_viewer);
  if (!list) {
    return nullptr;
  }
  for (int i = 0; i < list->count(); ++i) {
    if (list->item(i)->data(Qt::UserRole).toString() == p_tag) {
      return list->item(i);
    }
  }
  return nullptr;
}

void TestTagViewer2::testMultiNodeAllTagSelected() {
  QString nbId = createTestNotebook(m_tempDir.filePath("tv2_multi_all_nb"));
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "a.md");
  m_notebookService->createFile(nbId, "", "b.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "work"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "a.md", "work"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "b.md", "work"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier a, b;
  a.notebookId = b.notebookId = nbId;
  a.relativePath = "a.md";
  b.relativePath = "b.md";
  viewer.setNodeIds({a, b});

  auto *item = itemForTag(&viewer, "work");
  QVERIFY(item != nullptr);
  QCOMPARE(item->data(UserRole2).toInt(), static_cast<int>(TagViewer2::TagState::All));
  QVERIFY(!item->font().italic());
  QVERIFY(viewer.addedTags().isEmpty());
  QVERIFY(viewer.removedTags().isEmpty());
}

void TestTagViewer2::testMultiNodePartialState() {
  QString nbId = createTestNotebook(m_tempDir.filePath("tv2_multi_partial_nb"));
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "a.md");
  m_notebookService->createFile(nbId, "", "b.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "half"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "a.md", "half"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier a, b;
  a.notebookId = b.notebookId = nbId;
  a.relativePath = "a.md";
  b.relativePath = "b.md";
  viewer.setNodeIds({a, b});

  auto *item = itemForTag(&viewer, "half");
  QVERIFY(item != nullptr);
  QCOMPARE(item->data(UserRole2).toInt(), static_cast<int>(TagViewer2::TagState::Partial));
  QVERIFY(item->font().italic());
  QVERIFY(item->toolTip().contains(QStringLiteral("1")));
  QVERIFY(item->toolTip().contains(QStringLiteral("2")));
}

void TestTagViewer2::testPartialClickAddsToAll() {
  QString nbId = createTestNotebook(m_tempDir.filePath("tv2_partial_click_nb"));
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "a.md");
  m_notebookService->createFile(nbId, "", "b.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "half"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "a.md", "half"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier a, b;
  a.notebookId = b.notebookId = nbId;
  a.relativePath = "a.md";
  b.relativePath = "b.md";
  viewer.setNodeIds({a, b});

  auto *list = tagList(&viewer);
  auto *item = itemForTag(&viewer, "half");
  QVERIFY(item != nullptr);
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                    list->visualItemRect(item).center());

  QCOMPARE(item->data(UserRole2).toInt(), static_cast<int>(TagViewer2::TagState::All));
  QVERIFY(!item->font().italic());
  QVERIFY(viewer.addedTags().contains(QStringLiteral("half")));
  QVERIFY(!viewer.removedTags().contains(QStringLiteral("half")));
}

void TestTagViewer2::testAllClickRemovesFromAll() {
  QString nbId = createTestNotebook(m_tempDir.filePath("tv2_all_click_nb"));
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "a.md");
  m_notebookService->createFile(nbId, "", "b.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "work"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "a.md", "work"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "b.md", "work"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier a, b;
  a.notebookId = b.notebookId = nbId;
  a.relativePath = "a.md";
  b.relativePath = "b.md";
  viewer.setNodeIds({a, b});

  auto *list = tagList(&viewer);
  auto *item = itemForTag(&viewer, "work");
  QVERIFY(item != nullptr);
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                    list->visualItemRect(item).center());

  QCOMPARE(item->data(UserRole2).toInt(), static_cast<int>(TagViewer2::TagState::None));
  QVERIFY(viewer.removedTags().contains(QStringLiteral("work")));
  QVERIFY(!viewer.addedTags().contains(QStringLiteral("work")));
}

void TestTagViewer2::testUntouchedPartialTagStaysOutOfBothDeltas() {
  QString nbId = createTestNotebook(m_tempDir.filePath("tv2_untouched_partial_nb"));
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "a.md");
  m_notebookService->createFile(nbId, "", "b.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "half"));
  QVERIFY(m_tagCoreService->createTag(nbId, "other"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "a.md", "half"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier a, b;
  a.notebookId = b.notebookId = nbId;
  a.relativePath = "a.md";
  b.relativePath = "b.md";
  viewer.setNodeIds({a, b});

  // Touch only "other".
  auto *list = tagList(&viewer);
  auto *other = itemForTag(&viewer, "other");
  QVERIFY(other != nullptr);
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                    list->visualItemRect(other).center());

  QVERIFY(!viewer.addedTags().contains(QStringLiteral("half")));
  QVERIFY(!viewer.removedTags().contains(QStringLiteral("half")));
  QVERIFY(viewer.addedTags().contains(QStringLiteral("other")));
}

void TestTagViewer2::testTooltipShowsManualCoverage() {
  QString nbId = createTestNotebook(m_tempDir.filePath("tv2_tooltip_nb"));
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "a.md");
  m_notebookService->createFile(nbId, "", "b.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "work"));
  QVERIFY(m_tagCoreService->createTag(nbId, "none"));
  QVERIFY(m_tagCoreService->createTag(nbId, "half"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "a.md", "work"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "b.md", "work"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "a.md", "half"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier a, b;
  a.notebookId = b.notebookId = nbId;
  a.relativePath = "a.md";
  b.relativePath = "b.md";
  viewer.setNodeIds({a, b});

  QVERIFY(itemForTag(&viewer, "work")->toolTip().contains(QStringLiteral("Manual: 2 of 2 notes")));
  QCOMPARE(itemForTag(&viewer, "none")->toolTip(), QStringLiteral("none"));
  QVERIFY(itemForTag(&viewer, "half")->toolTip().contains(QStringLiteral("Manual: 1 of 2 notes")));
}

// A target whose tags cannot be read must not be counted as "has no tags":
// NotebookCoreService::getFileInfo returns an EMPTY object on failure, so
// counting it would show a universally applied tag as Partial, and two clicks on
// that item would untag it from every file that legitimately had it.
void TestTagViewer2::testUnreadableTargetIsExcludedFromTriState() {
  QString nbId = createTestNotebook(m_tempDir.filePath("tv2_unreadable_nb"));
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "a.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "work"));
  QVERIFY(m_tagCoreService->tagFile(nbId, "a.md", "work"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier a, bogus;
  a.notebookId = bogus.notebookId = nbId;
  a.relativePath = "a.md";
  // Never created — getFileInfo fails for it.
  bogus.relativePath = "does-not-exist.md";
  viewer.setNodeIds({a, bogus});

  QCOMPARE(viewer.unreadableTargetCount(), 1);

  auto *item = itemForTag(&viewer, "work");
  QVERIFY(item != nullptr);
  // All readable targets carry it, so it is All — NOT Partial.
  QCOMPARE(item->data(UserRole2).toInt(), static_cast<int>(TagViewer2::TagState::All));
  QVERIFY(!item->font().italic());
}

// save() is the legacy single-node overwrite path (TagPopup2 only). Reaching it
// with a batch selection would write only the first file's whole tag array and
// silently drop the rest.
void TestTagViewer2::testSaveRefusesMultiNodeSelection() {
  QString nbId = createTestNotebook(m_tempDir.filePath("tv2_save_guard_nb"));
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "a.md");
  m_notebookService->createFile(nbId, "", "b.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "work"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier a, b;
  a.notebookId = b.notebookId = nbId;
  a.relativePath = "a.md";
  b.relativePath = "b.md";
  viewer.setNodeIds({a, b});

  QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("single-node legacy path")));
  QVERIFY(!viewer.save());

  // Neither file was touched.
  for (const auto &path : {QStringLiteral("a.md"), QStringLiteral("b.md")}) {
    const auto tags =
        m_notebookService->getFileInfo(nbId, path).value(QStringLiteral("tags")).toArray();
    QVERIFY(tags.isEmpty());
  }
}

// The tri-state cycle is not self-inverse (Partial -> All -> None), so exactly
// ONE toggle may happen per gesture. itemActivated is deliberately not connected;
// Return is routed through the viewer's event filter instead.
void TestTagViewer2::testReturnOnListTogglesExactlyOnce() {
  QString nbId = createTestNotebook(m_tempDir.filePath("tv2_return_toggle_nb"));
  QVERIFY(!nbId.isEmpty());

  m_notebookService->createFile(nbId, "", "a.md");
  QVERIFY(m_tagCoreService->createTag(nbId, "work"));

  TagViewer2 viewer(m_serviceLocator);
  NodeIdentifier a;
  a.notebookId = nbId;
  a.relativePath = "a.md";
  viewer.setNodeIds({a});

  auto *list = tagList(&viewer);
  auto *item = itemForTag(&viewer, "work");
  QVERIFY(item != nullptr);
  list->setCurrentItem(item);
  QCOMPARE(item->data(UserRole2).toInt(), static_cast<int>(TagViewer2::TagState::None));

  QTest::keyClick(list, Qt::Key_Return);

  // One toggle: None -> All. A double fire would have landed back on None.
  QCOMPARE(item->data(UserRole2).toInt(), static_cast<int>(TagViewer2::TagState::All));
  QVERIFY(viewer.addedTags().contains(QStringLiteral("work")));
}

void TestTagViewer2::testMarkdownAndManualSources() {
  const auto root = m_tempDir.filePath("tv2_sources");
  const auto nb = createTestNotebook(root);
  QVERIFY(!m_notebookService->createFile(nb, "", "test.md").isEmpty());
  QVERIFY(!m_notebookService->createFile(nb, "", "other.md").isEmpty());
  QVERIFY(m_tagCoreService->createTag(nb, "mixed"));
  QVERIFY(m_tagCoreService->createTag(nb, "topic"));
  QVERIFY(m_tagCoreService->tagFile(nb, "test.md", "mixed"));
  const QByteArray source = "---\ntags: [mixed, yaml]\n---\n#mixed #body #body\n";
  QFile file(root + "/test.md");
  QVERIFY(file.open(QIODevice::WriteOnly));
  QCOMPARE(file.write(source), source.size());
  file.close();
  QFile other(root + "/other.md");
  QVERIFY(other.open(QIODevice::WriteOnly));
  QCOMPARE(other.write("#project/topic"), 14);
  other.close();

  TagViewer2 viewer(m_serviceLocator);
  viewer.resize(480, 300);
  viewer.setNodeId({nb, "test.md"});
  viewer.show();
  auto *list = tagList(&viewer);
  QCOMPARE(list->count(), 5);
  QVERIFY(!itemForTag(&viewer, "project"));
  auto *mixed = itemForTag(&viewer, "mixed");
  auto *body = itemForTag(&viewer, "body");
  auto *yaml = itemForTag(&viewer, "yaml");
  QVERIFY(mixed && body && yaml);
  QCOMPARE(body->text(), QStringLiteral("body"));
  for (auto *item : {mixed, body, yaml}) {
    QVERIFY(list->row(item) < 3);
    QCOMPARE(item->data(UserRole2).toInt(), int(TagViewer2::TagState::All));
  }
  QCOMPARE(body->toolTip(), QStringLiteral("body\nInline tag\nEdit this tag in the note"));
  QVERIFY(mixed->toolTip().contains("Manual tag\nInline tag\nYAML tag"));
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                    list->visualItemRect(body).center());
  list->setCurrentItem(yaml);
  QTest::keyClick(list, Qt::Key_Return);
  auto *search = searchEdit(&viewer);
  search->setText("#body");
  QTest::keyClick(search, Qt::Key_Return);
  QVERIFY(viewer.addedTags().isEmpty());
  QVERIFY(viewer.removedTags().isEmpty());
  QVERIFY(viewer.save());
  list->setCurrentItem(mixed);
  QTest::keyClick(list, Qt::Key_Return);
  QCOMPARE(viewer.removedTags(), QSet<QString>{"mixed"});
  QCOMPARE(mixed->data(UserRole2).toInt(), int(TagViewer2::TagState::All));
  QVERIFY(!mixed->toolTip().contains("Manual tag"));
  QTest::keyClick(list, Qt::Key_Return);
  QVERIFY(viewer.removedTags().isEmpty());
  QVERIFY(viewer.addedTags().isEmpty());
  QTest::keyClick(list, Qt::Key_Return);
  search->setText("project/topic");
  QTest::keyClick(search, Qt::Key_Return);
  QCOMPARE(viewer.addedTags(), QSet<QString>{"project/topic"});
  QCOMPARE(m_tagCoreService->listTags(nb).size(), 2);
  QVERIFY(viewer.save());
  QCOMPARE(m_notebookService->getFileInfo(nb, "test.md").value("tags").toArray(),
           QJsonArray({QStringLiteral("project/topic")}));
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), source);
  viewer.setNodeId({nb, "test.md"});
  QVERIFY(itemForTag(&viewer, "mixed")->toolTip().contains("Edit this tag in the note"));
}

void TestTagViewer2::testMixedBatchCoverage() {
  const auto root = m_tempDir.filePath("tv2_mixed_batch");
  const auto nb = createTestNotebook(root);
  for (const auto &name : {"a.md", "b.md"}) {
    QVERIFY(!m_notebookService->createFile(nb, "", name).isEmpty());
  }
  QVERIFY(m_tagCoreService->createTag(nb, "shared"));
  QVERIFY(m_tagCoreService->tagFile(nb, "a.md", "shared"));
  QFile file(root + "/b.md");
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("---\ntags: [only]\n---\n#only #shared");
  file.close();
  TagViewer2 viewer(m_serviceLocator);
  viewer.setNodeIds({{nb, "a.md"}, {nb, "b.md"}, {nb, "missing.md"}});
  auto *list = tagList(&viewer);
  auto *shared = itemForTag(&viewer, "shared");
  auto *only = itemForTag(&viewer, "only");
  QVERIFY(shared && only);
  QCOMPARE(viewer.unreadableTargetCount(), 1);
  QCOMPARE(shared->data(UserRole2).toInt(), int(TagViewer2::TagState::All));
  QCOMPARE(only->data(UserRole2).toInt(), int(TagViewer2::TagState::Partial));
  QVERIFY(only->toolTip().contains("Inline: 1 of 2 notes"));
  QVERIFY(only->toolTip().contains("YAML: 1 of 2 notes"));
  list->setCurrentItem(only);
  QTest::keyClick(list, Qt::Key_Return);
  QVERIFY(viewer.addedTags().isEmpty());
  list->setCurrentItem(shared);
  QTest::keyClick(list, Qt::Key_Return);
  QCOMPARE(viewer.addedTags(), QSet<QString>{"shared"});
  QTest::keyClick(list, Qt::Key_Return);
  QCOMPARE(viewer.removedTags(), QSet<QString>{"shared"});
  QCOMPARE(shared->data(UserRole2).toInt(), int(TagViewer2::TagState::Partial));
}

void TestTagViewer2::testDiscoveredLeafPath() {
  const auto root = m_tempDir.filePath("tv2_leaf");
  const auto nb = createTestNotebook(root);
  for (const auto &name : {"body", "other"}) {
    const auto filename = QString(name) + ".md";
    QVERIFY(!m_notebookService->createFile(nb, "", filename).isEmpty());
    QFile file(root + "/" + filename);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QByteArray("#") + name);
  }
  TagViewer2 viewer(m_serviceLocator);
  viewer.setNodeId({nb, "body.md"});
  auto *list = tagList(&viewer);
  auto *search = searchEdit(&viewer);
  for (const auto &name : {"body", "other"}) {
    search->setText(QStringLiteral("project/") + name);
    QTest::keyClick(search, Qt::Key_Return);
    QCOMPARE(list->findItems(name, Qt::MatchExactly).size(), 1);
    QVERIFY(viewer.addedTags().contains(name));
  }
  const auto tags = m_tagCoreService->listTags(nb);
  QCOMPARE(tags.size(), 3);
  for (const auto &tag : tags) {
    if (tag.m_name != "project")
      QCOMPARE(tag.m_parent, QStringLiteral("project"));
  }
  list->setCurrentItem(itemForTag(&viewer, "body"));
  QTest::keyClick(list, Qt::Key_Return);
  QCOMPARE(viewer.addedTags(), QSet<QString>{"other"});
  QVERIFY(viewer.save());
  QCOMPARE(m_notebookService->getFileInfo(nb, "body.md").value("tags").toArray(),
           QJsonArray({QStringLiteral("other")}));
}

void TestTagViewer2::testUnconfiguredBatchAssignment() {
  const auto root = m_tempDir.filePath("tv2_legacy");
  const auto nb = createTestNotebook(root);
  for (const auto &name : {"a.md", "b.md"}) {
    QVERIFY(!m_notebookService->createFile(nb, "", name).isEmpty());
  }
  QVERIFY(m_notebookService->closeNotebook(nb));
  QFile folder(root + "/vx_notebook/contents/vx.json");
  QVERIFY(folder.open(QIODevice::ReadOnly));
  auto json = QJsonDocument::fromJson(folder.readAll()).object();
  folder.close();
  auto files = json.value("files").toArray();
  auto first = files.at(0).toObject();
  first.insert("tags", QJsonArray({QStringLiteral("legacy")}));
  files[0] = first;
  json.insert("files", files);
  QVERIFY(folder.open(QIODevice::WriteOnly));
  folder.write(QJsonDocument(json).toJson());
  folder.close();
  QFile note(root + "/b.md");
  QVERIFY(note.open(QIODevice::WriteOnly));
  note.write("#legacy");
  note.close();
  QCOMPARE(m_notebookService->openNotebook(root), nb);
  TagViewer2 viewer(m_serviceLocator);
  viewer.setNodeIds({{nb, "a.md"}, {nb, "b.md"}});
  auto *list = tagList(&viewer);
  auto *item = itemForTag(&viewer, "legacy");
  QVERIFY(item && item->toolTip().contains("Manual: 1 of 2 notes"));
  QVERIFY(m_tagCoreService->listTags(nb).isEmpty());
  list->setCurrentItem(item);
  QTest::keyClick(list, Qt::Key_Return);
  QCOMPARE(viewer.addedTags(), QSet<QString>{"legacy"});
  QVERIFY(viewer.prepareAssignments());
  QVERIFY(m_tagService->tagFile(nb, "b.md", "legacy"));
}

} // namespace tests

QTEST_MAIN(tests::TestTagViewer2)
#include "test_tagviewer2.moc"
