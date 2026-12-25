// SPDX-License-Identifier: LGPL-3.0-or-later
//
// test_markdownviewer_js.cpp
//
// Real viewer JavaScript behavior, from native-channel startup through rendering
// and code-block interaction. Initialization joins DOM load and native readiness;
// neither may construct helpers or publish headings/copy targets on its own.
// Real QWebEngine fixtures exercise both orders and the first rendered document.
// The narrow QJSEngine task-list seam also checks listener idempotence: a double
// listener would toggle the source line twice per click.

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJSEngine>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryDir>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QtTest>

#include <memory>
#include <utility>

#include <utils/markdownhtmlrenderer.h>
#include <utils/sectionnumberutils.h>
#include <vtextedit/syntaxhighlighting.h>

namespace tests {

namespace {

QString webDir() {
#ifdef VNOTE_SRC_DIR
  return QStringLiteral(VNOTE_SRC_DIR) + QStringLiteral("/data/extra/web");
#else
  return QDir::currentPath() + QStringLiteral("/../../../src/data/extra/web");
#endif
}

QString readFile(const QString &p_path, QString *p_error) {
  QFile f(p_path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    *p_error = QStringLiteral("cannot open %1").arg(p_path);
    return QString();
  }
  return QString::fromUtf8(f.readAll());
}

// Host environment. QJSEngine gives no DOM and no QWebChannel.
// @p_initializedAtChannel: whether the DOM load prerequisite has arrived
// before the QWebChannel callback. Initialization itself joins both prerequisites.
QString prelude(bool p_initializedAtChannel) {
  return QStringLiteral(R"JS(
var window = this;
var console = { log: function(){}, warn: function(){}, error: function(){} };

window.__listeners = [];
window.__container = {
  addEventListener: function(type, cb) { window.__listeners.push({ type: type, cb: cb }); }
};

window.__reverted = [];
var document = {
  querySelector: function(sel) {
    return { set checked(v) { window.__reverted.push(sel); }, get checked() { return true; } };
  }
};

window.__readyCallbacks = [];
window.vxcore = {
  windowLoaded: %1,
  initialized: false,
  contentContainer: null,
  tryInitialize: function() {
    if (this.initialized || !this.windowLoaded || !window.vxMarkdownAdapter) { return; }
    this.contentContainer = window.__container;
    this.initialized = true;
    for (var i = 0; i < window.__readyCallbacks.length; ++i) {
      window.__readyCallbacks[i]();
    }
  },
  on: function(evt, cb) { if (evt === 'ready') { window.__readyCallbacks.push(cb); } },
  kickOffMarkdown: function() {},
  documentGeneration: 'document-1',
  setRenderedHtml: function() {}, scrollToLine: function() {}, scrollToAnchor: function() {},
  scroll: function() {}, crossCopy: function() {},
  findText: function() {}, saveContent: function() {}, graphRenderDataReady: function() {}
};

// Fire the other prerequisite through the same initialization barrier.
window.__fireReady = function() {
  window.vxcore.windowLoaded = true;
  window.vxcore.tryInitialize();
};

window.__toggleCalls = [];
function makeSignal() {
  var handlers = [];
  return {
    connect: function(h) { handlers.push(h); },
    emit: function() {
      var args = arguments;
      for (var i = 0; i < handlers.length; ++i) { handlers[i].apply(null, args); }
    }
  };
}

window.__adapter = {
  htmlUpdated: makeSignal(), editLineNumberUpdated: makeSignal(),
  anchorScrollRequested: makeSignal(), scrollRequested: makeSignal(),
  sourcePositionRequested: makeSignal(),
  crossCopyRequested: makeSignal(),
  findTextRequested: makeSignal(), contentRequested: makeSignal(),
  graphRenderDataReady: makeSignal(), taskListToggleRejected: makeSignal(),
  codeBlocksHighlighted: makeSignal(), highlightCodeBlocks: function() {},
  presentationModeRequested: makeSignal(), setPresentationState: function() {},
  toggleTaskListItem: function(generation, line, checked) {
    window.__toggleCalls.push({ generation: generation, line: line, checked: checked });
  }
};

window.vxWebJobs = { bind: function() {}, setReady: function() {} };
var qt = { webChannelTransport: {} };
function QWebChannel(transport, cb) { cb({ objects: { vxAdapter: window.__adapter } }); }

// A checkbox click target. @p_line is the data-source-line of the enclosing li,
// or null to model a checkbox with no source mapping.
window.__makeEvent = function(line, checked) {
  var el = {
    tagName: 'INPUT',
    checked: checked,
    classList: { contains: function(c) { return c === 'task-list-item-checkbox'; } },
    closest: function(sel) {
      if (line === null) { return null; }
      return { getAttribute: function() { return String(line); } };
    }
  };
  return { target: el };
};

window.__click = function(event) {
  for (var i = 0; i < window.__listeners.length; ++i) {
    if (window.__listeners[i].type === 'click') { window.__listeners[i].cb(event); }
  }
};
)JS")
      .arg(p_initializedAtChannel ? QStringLiteral("true") : QStringLiteral("false"));
}

QString foldingPrelude() {
  return QStringLiteral(R"JS(
var window = this;
var console = { log: function(){}, info: function(){}, warn: function(){}, error: function(){} };

function ClassList(node) { this.node = node; }
ClassList.prototype.contains = function(name) {
  return this.node.className.split(/\s+/).indexOf(name) >= 0;
};
ClassList.prototype.add = function(name) {
  if (!this.contains(name)) {
    this.node.className = (this.node.className + ' ' + name).trim();
  }
};
ClassList.prototype.remove = function(name) {
  this.node.className = this.node.className.split(/\s+/).filter(function(item) {
    return item && item !== name;
  }).join(' ');
};

function TextNode(text) {
  this.parentNode = null;
  this.childNodes = [];
  this.textContent = String(text);
}

function Element(tagName) {
  this.tagName = tagName.toUpperCase();
  this.parentNode = null;
  this.childNodes = [];
  this.attributes = {};
  this.className = '';
  this.classList = new ClassList(this);
  this.hidden = false;
  this._listeners = {};
  this._rect = { y: 100, top: 100, bottom: 120 };
}
Object.defineProperty(Element.prototype, 'id', {
  get: function() { return this.attributes.id || ''; },
  set: function(value) { this.attributes.id = String(value); }
});
Object.defineProperty(Element.prototype, 'textContent', {
  get: function() {
    var text = '';
    for (var i = 0; i < this.childNodes.length; ++i) {
      text += this.childNodes[i].textContent;
    }
    return text;
  },
  set: function(value) {
    while (this.childNodes.length) {
      this.removeChild(this.childNodes[0]);
    }
    if (String(value)) { this.appendChild(new TextNode(value)); }
  }
});
Object.defineProperty(Element.prototype, 'firstChild', {
  get: function() { return this.childNodes.length ? this.childNodes[0] : null; }
});
Object.defineProperty(Element.prototype, 'children', {
  get: function() { return this.childNodes.filter(function(node) { return !!node.tagName; }); }
});
Object.defineProperty(Element.prototype, 'firstElementChild', {
  get: function() { return this.children.length ? this.children[0] : null; }
});
Object.defineProperty(Element.prototype, 'nextElementSibling', {
  get: function() {
    if (!this.parentNode) { return null; }
    var siblings = this.parentNode.children;
    var idx = siblings.indexOf(this);
    return idx >= 0 && idx + 1 < siblings.length ? siblings[idx + 1] : null;
  }
});
Element.prototype.appendChild = function(child) {
  if (child.parentNode) { child.parentNode.removeChild(child); }
  this.childNodes.push(child);
  child.parentNode = this;
  return child;
};
Element.prototype.insertBefore = function(child, reference) {
  if (child.parentNode) { child.parentNode.removeChild(child); }
  var idx = reference ? this.childNodes.indexOf(reference) : -1;
  if (idx < 0) { this.childNodes.push(child); }
  else { this.childNodes.splice(idx, 0, child); }
  child.parentNode = this;
  return child;
};
Element.prototype.removeChild = function(child) {
  var idx = this.childNodes.indexOf(child);
  if (idx >= 0) { this.childNodes.splice(idx, 1); child.parentNode = null; }
  return child;
};
Element.prototype.setAttribute = function(name, value) {
  this.attributes[name] = String(value);
  if (name === 'class') { this.className = String(value); }
};
Element.prototype.getAttribute = function(name) {
  return Object.prototype.hasOwnProperty.call(this.attributes, name) ? this.attributes[name] : null;
};
Element.prototype.addEventListener = function(type, callback) {
  if (!this._listeners[type]) { this._listeners[type] = []; }
  this._listeners[type].push(callback);
};
Element.prototype.click = function() {
  var event = { target: this, defaultPrevented: false,
                preventDefault: function() { this.defaultPrevented = true; } };
  var node = this;
  while (node) {
    var listeners = node._listeners && node._listeners.click ? node._listeners.click.slice() : [];
    for (var i = 0; i < listeners.length; ++i) { listeners[i](event); }
    node = node.parentNode;
  }
};
Element.prototype.contains = function(node) {
  while (node) {
    if (node === this) { return true; }
    node = node.parentNode;
  }
  return false;
};
Element.prototype.getBoundingClientRect = function() { return this._rect; };
Element.prototype.scrollIntoView = function() { this._scrolledIntoView = true; };

function matchesSelector(node, selector) {
  if (!node.tagName) { return false; }
  if (selector.charAt(0) === '#') { return node.id === selector.substr(1); }
  var parts = selector.split('.');
  var tag = parts[0];
  var cls = parts.length > 1 ? parts[1] : '';
  return (!tag || node.tagName === tag.toUpperCase()) && (!cls || node.classList.contains(cls));
}
Element.prototype.querySelectorAll = function(selector) {
  var selectors = selector.split(',').map(function(item) { return item.trim(); });
  var found = [];
  function visit(parent) {
    for (var i = 0; i < parent.childNodes.length; ++i) {
      var child = parent.childNodes[i];
      for (var j = 0; j < selectors.length; ++j) {
        if (matchesSelector(child, selectors[j])) { found.push(child); break; }
      }
      visit(child);
    }
  }
  visit(this);
  return found;
};
Element.prototype.querySelector = function(selector) {
  var found = this.querySelectorAll(selector);
  return found.length ? found[0] : null;
};
Element.prototype.getElementsByClassName = function(name) {
  return this.querySelectorAll('.' + name);
};

var document = {
  body: new Element('body'),
  documentElement: { scrollHeight: 1000, clientHeight: 500, scrollTop: 0 },
  readyState: 'complete',
  createElement: function(tag) { return new Element(tag); },
  createTextNode: function(text) { return new TextNode(text); },
  createElementNS: function(namespaceUri, tag) { return new Element(tag); },
  getElementById: function(id) { return this.body.querySelector('#' + id); },
  querySelector: function(selector) {
    var parts = selector.trim().split(/\s+/);
    var node = this.body.querySelector(parts[0]);
    for (var i = 1; node && i < parts.length; ++i) { node = node.querySelector(parts[i]); }
    return node;
  },
  addEventListener: function() {}
};
window.addEventListener = function() {};
window.setTimeout = function(callback) { callback(); };
// Timers above complete synchronously, so no callback remains to cancel.
window.clearTimeout = function() {};
window.scrollTo = function() {};

function add(parent, tag, id, text, className) {
  var node = document.createElement(tag);
  if (id) { node.id = id; }
  if (text) { node.textContent = text; }
  if (className) { node.className = className; }
  parent.appendChild(node);
  return node;
}

window.__makeHeadingFixture = function() {
  document.body = new Element('body');
  var container = add(document.body, 'div', 'vx-content');
  var alpha = add(container, 'h1', 'alpha', 'Alpha');
  var anchor = add(alpha, 'a', '', '', 'vx-header-anchor');
  add(container, 'p', 'alpha-body', 'A');
  var child = add(container, 'h2', 'child', 'Child');
  add(container, 'p', '', 'C');
  var grandchild = add(container, 'h3', 'grandchild', 'Grandchild');
  add(container, 'p', '', 'G');
  var peer = add(container, 'h2', 'peer', 'Peer');
  var empty = add(container, 'h2', 'empty', 'Empty');
  var beta = add(container, 'h1', 'beta', 'Beta');
  var tail = add(container, 'p', 'tail', 'Tail');
  var quote = add(container, 'blockquote', 'quote');
  var quoted = add(quote, 'h2', 'quoted', 'Quoted');
  add(quote, 'p', '', 'Quote body');
  var afterQuote = add(container, 'p', 'after-quote', 'After quote');

  var handlers = {};
  var adapter = {
    on: function(name, callback) { handlers[name] = callback; },
    isScrollMuted: function() { return false; },
    muteScroll: function() {}, unmuteScroll: function() {},
    setHeadings: function(headings, hasSectionNumber) {
      this.headings = headings; this.hasSectionNumber = hasSectionNumber;
    },
    setCurrentHeadingAnchor: function(index, anchorId) {
      this.currentHeadingIndex = index; this.currentHeadingAnchor = anchorId;
    },
    setTopLineNumber: function() {}
  };
  window.__nodes = { container: container, alpha: alpha, anchor: anchor, child: child,
                     grandchild: grandchild, peer: peer, empty: empty, beta: beta,
                     tail: tail, quote: quote, quoted: quoted, afterQuote: afterQuote };
  window.__adapter = adapter;
  window.__mapper = new window.__NodeLineMapper(adapter, container);
};

window.__buttonFor = function(heading) {
  return heading.querySelector('button.vx-heading-fold-toggle');
};
window.__contentFor = function(heading) {
  return document.getElementById(window.__buttonFor(heading).getAttribute('aria-controls'));
};
)JS");
}

} // namespace

class TestMarkdownViewerJs : public QObject {
  Q_OBJECT

private slots:
  void testCrossCopy_localImages_data();
  void testCrossCopy_localImages();
  void testCrossCopy_warmViewerImage();
  void testCrossCopy_svgImages_data();
  void testCrossCopy_svgImages();
  void testCrossCopy_katexImages_data();
  void testCrossCopy_katexImages();
  void testPresentation_followsThemeAndRestoresReader();
  void testPresentation_groupingAndRestoration();
  void testPresentation_pinnedHeaderScrolling();
  void testPresentation_cancellationRenderAndExport();
  void testPresentation_lazyLoadAndCancellationDuringLoad();
  void testPresentation_orderedListMarkersNotClipped();
  void testMarkJs_lazyLoadCoalescingAndClear();
  void testWarmShell_setBaseUrlAndScriptFolderFallback();
  void testNavigation_visibleRectangles_data();
  void testNavigation_visibleRectangles();
  void testNavigation_staleSnapshots();
  void testNavigation_protectedDestinations();
  void testAsciiDoc_nativeRangesAndRestrictedJobs();
  void testContextLink_hitTesting_data();
  void testContextLink_hitTesting();
  void testContextLink_protectedDestinations();
  void testContextLink_renderReadiness();
  void testCustomAnchors_data();
  void testCustomAnchors();
  void testSanitizedUrls_data();
  void testSanitizedUrls();
  void testSanitizedUrls_activation();
  void testMathHeadings_linkTargets();
  void testCmarkMathTableDom_data();
  void testCmarkMathTableDom();
  void testMathRenderer_initializationFanout();
  void testMathRenderer_failedInitializationReleasesPass();
  void testMathRenderer_ignoresUnrelatedFontReadiness();
  void testMathRenderer_exportImages_data();
  void testMathRenderer_exportImages();
  void testInstall_loadBeforeChannel();
  void testInstall_channelBeforeLoad();
  void testInstall_onlyOnce();
  void testStartup_jointDomChannelBarrier_data();
  void testStartup_jointDomChannelBarrier();
  void testStartup_initializesOnDomContentLoadedBeforeWindowLoad();
  void testClick_forwardsLineAndState();
  void testClick_noSourceLineReverts();
  void testReject_revertsCheckbox();
  void testTaskList_nativeSourceMapping();
  void testHashtags_readerStyleAndSelection();
  void testComments_selectionProjection();
  void testComments_liveHighlightsAndExport();
  void testDocument_latestPendingAndCompletion();
  void testCodeHighlight_batchesPreserveText();
  void testCodeHighlight_zeroAndDisabled_data();
  void testCodeHighlight_zeroAndDisabled();
  void testCodeHighlight_terminalRecovery_data();
  void testCodeHighlight_terminalRecovery();
  void testCodeHighlight_codeBlockBackgroundOverrideAndFallback();
  void testCodeActions_layoutCopyAndOffline();
  void testHeadingFolding_enabledAndDisabledDecoration();
  void testHeadingFolding_hierarchyBoundaries();
  void testHeadingFolding_buttonOnlyAndNestedState();
  void testHeadingFolding_refreshAndStaticBootstrapAreIdempotent();
  void testHeadingFolding_navigationExpandsAncestors();
  void testSectionNumber_policyParity_data();
  void testSectionNumber_policyParity();
  void testSectionNumber_reapplicationPreservesDom();
  void testSectionNumber_renderLifecycleAndFolding();
  void testWaveDrom_json5ParserAndSanitizer();
  void testWaveDrom_serializationXssNeutralized();
  void testDiagramSanitization_ordinaryAnchorsAndNativeGraphviz();
  void testMermaid_strictSecurityLockedUnderProtectFromXss();
  void testScrollDirectionAndPresentationRouting();

private:
  void runCrossCopyScript(const QString &p_script, const QUrl &p_baseUrl, QJsonObject &p_result);
  // Evaluates the prelude plus the real markdownviewer.js.
  void setup(QJSEngine &p_engine, bool p_initializedAtChannel);
  void setupHeadingFolding(QJSEngine &p_engine);
  void setupSectionNumber(QJSEngine &p_engine);
  void setupMath(QWebEnginePage &p_page);
  void setupPresentationPage(QWebEnginePage &p_page);
  void setPresentationActive(QWebEnginePage &p_page, bool p_active, bool p_darkTheme = true);
  void setupNavigationPage(QWebEnginePage &p_page, bool p_protected = false);
  void setupNavigationChannel(QWebEnginePage &p_page);
  void setupCommentPage(QWebEnginePage &p_page, const QString &p_source);
  void renderNavigationDocument(QWebEnginePage &p_page, const QString &p_markdown,
                                const QString &p_generation, bool p_wait = true);
  void waitForDocument(QWebEnginePage &p_page, const QString &p_generation);
  void evaluateNavigation(QWebEnginePage &p_page, const QString &p_script, QJsonObject &p_result);
  void setupCodePage(QWebEnginePage &p_page, bool p_highlighter = true,
                     bool p_actionsFirst = false);
  void takeCodeRequest(QWebEnginePage &p_page, QJsonObject &p_request);
  void deliverCodeResult(QWebEnginePage &p_page, const QJsonObject &p_request,
                         const QJsonObject &p_result);
  QJsonObject highlightCodeRequest(const QJsonObject &p_request);
};

void TestMarkdownViewerJs::runCrossCopyScript(const QString &p_script, const QUrl &p_baseUrl,
                                              QJsonObject &p_result) {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  QSignalSpy loaded(&page, &QWebEnginePage::loadFinished);
  page.setHtml(QStringLiteral("<!doctype html><html><body></body></html>"), p_baseUrl);
  QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 10000);
  QVERIFY(loaded.at(0).at(0).toBool());
  QString source;
  QString error;
  for (const auto *name : {"utils.js", "svg-to-image.js", "crosscopy.js"}) {
    source += readFile(webDir() + QStringLiteral("/js/") + QLatin1String(name), &error) +
              QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  source += QStringLiteral(R"JS(
(async function() {
%1
})().then(function(result) {
  window.__crossCopyResult = JSON.stringify(result);
  document.title = 'cross-copy-finished';
}, function(error) {
  window.__crossCopyResult = JSON.stringify({error: String(error) + '\n' + error.stack});
  document.title = 'cross-copy-finished';
});
)JS")
                .arg(p_script);
  page.runJavaScript(source);
  QTRY_COMPARE_WITH_TIMEOUT(page.title(), QStringLiteral("cross-copy-finished"), 60000);
  const auto state = std::make_shared<std::pair<bool, QVariant>>(false, QVariant());
  page.runJavaScript(QStringLiteral("window.__crossCopyResult"), [state](const QVariant &p_value) {
    state->second = p_value;
    state->first = true;
  });
  QTRY_VERIFY_WITH_TIMEOUT(state->first, 10000);
  const auto result = QJsonDocument::fromJson(state->second.toString().toUtf8());
  QVERIFY2(result.isObject(), qPrintable(state->second.toString()));
  p_result = result.object();
  QVERIFY2(!p_result.contains(QStringLiteral("error")),
           qPrintable(p_result.value(QStringLiteral("error")).toString()));
}

void TestMarkdownViewerJs::testCrossCopy_localImages_data() {
  QTest::addColumn<QString>("target");
  QTest::newRow("wechat") << QStringLiteral("WeChat Public Account Editor");
  QTest::newRow("evernote") << QStringLiteral("Evernote");
}

void TestMarkdownViewerJs::testCrossCopy_localImages() {
  QFETCH(QString, target);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto imagePath = dir.filePath(QString::fromUtf8("local 图片.PNG"));
  QImage image(3, 2, QImage::Format_ARGB32);
  image.fill(QColor(17, 85, 153));
  QVERIFY(image.save(imagePath));
  QFile pngFile(imagePath);
  QVERIFY(pngFile.open(QIODevice::ReadOnly));
  const auto png = pngFile.readAll();
  const auto gif =
      QByteArray::fromBase64("R0lGODlhAQABAIAAAP///wAAACH5BAEAAAAALAAAAAABAAEAAAICRAEAOw==");
  QFile gifFile(dir.filePath(QStringLiteral("animation.gif")));
  QVERIFY(gifFile.open(QIODevice::WriteOnly));
  QCOMPARE(gifFile.write(gif), gif.size());
  gifFile.close();
  const auto dataUrl =
      QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
  const QJsonObject fixtures{
      {QStringLiteral("target"), target},
      {QStringLiteral("absolute"), QUrl::fromLocalFile(imagePath).toString()},
      {QStringLiteral("data"), dataUrl}};
  QJsonObject result;
  runCrossCopyScript(
      QStringLiteral("const fixtures = %1;\n")
              .arg(QString::fromUtf8(QJsonDocument(fixtures).toJson(QJsonDocument::Compact))) +
          QStringLiteral(R"JS(
let result;
const copy = new CrossCopy({setCrossCopyTargets() {}, setCrossCopyResult(id, stamp, html) {result = html;}});
const html = '<img id="relative" src="local%20图片.PNG" srcset="unused.png 2x" alt="caption" '
    + 'title="title" width="30" height="20" style="border:1px solid;vertical-align:middle">'
    + '<img id="absolute" src="' + fixtures.absolute + '">'
    + '<img id="gif" src="animation.gif"><img id="missing" src="missing.png">'
    + '<img id="https" src="https://example.invalid/image.png">'
    + '<img id="http" src="http://example.invalid/image.png">'
    + '<img id="protocol" src="//example.invalid/image.png">'
    + '<img id="empty" src=" "><img id="absent">'
    + '<img id="data" src="' + fixtures.data + '">';
await copy.crossCopy(1, 2, fixtures.target, document.baseURI, html);
const doc = new DOMParser().parseFromString(result, 'text/html');
const sources = {};
doc.querySelectorAll('img').forEach(img => { sources[img.id] = img.getAttribute('src'); });
const img = doc.getElementById('relative');
return {sources, count: doc.querySelectorAll('img').length, alt: img.alt, title: img.title,
    width: img.width, height: img.height, border: img.style.borderTopWidth,
    align: img.style.verticalAlign, srcset: img.hasAttribute('srcset'),
    fragments: result.includes('<!--StartFragment-->') && result.includes('<!--EndFragment-->')};
)JS"),
      QUrl::fromLocalFile(dir.path() + QLatin1Char('/')), result);
  const auto sources = result.value(QStringLiteral("sources")).toObject();
  QCOMPARE(sources.value(QStringLiteral("relative")).toString(), dataUrl);
  QCOMPARE(sources.value(QStringLiteral("absolute")).toString(), dataUrl);
  QCOMPARE(sources.value(QStringLiteral("gif")).toString(),
           QStringLiteral("data:image/gif;base64,") + QString::fromLatin1(gif.toBase64()));
  QCOMPARE(sources.value(QStringLiteral("data")).toString(), dataUrl);
  QCOMPARE(sources.value(QStringLiteral("missing")).toString(), QStringLiteral("missing.png"));
  QCOMPARE(sources.value(QStringLiteral("https")).toString(),
           QStringLiteral("https://example.invalid/image.png"));
  QCOMPARE(sources.value(QStringLiteral("http")).toString(),
           QStringLiteral("http://example.invalid/image.png"));
  QCOMPARE(sources.value(QStringLiteral("protocol")).toString(),
           QStringLiteral("//example.invalid/image.png"));
  QCOMPARE(sources.value(QStringLiteral("empty")).toString(), QStringLiteral(" "));
  QVERIFY(sources.value(QStringLiteral("absent")).isNull());
  QCOMPARE(result.value(QStringLiteral("count")).toInt(), 10);
  QCOMPARE(result.value(QStringLiteral("alt")).toString(), QStringLiteral("caption"));
  QCOMPARE(result.value(QStringLiteral("title")).toString(), QStringLiteral("title"));
  QCOMPARE(result.value(QStringLiteral("width")).toInt(), 30);
  QCOMPARE(result.value(QStringLiteral("height")).toInt(), 20);
  QCOMPARE(result.value(QStringLiteral("border")).toString(), QStringLiteral("1px"));
  QCOMPARE(result.value(QStringLiteral("align")).toString(), QStringLiteral("middle"));
  QVERIFY(!result.value(QStringLiteral("srcset")).toBool());
  QCOMPARE(result.value(QStringLiteral("fragments")).toBool(),
           target == QStringLiteral("Evernote"));
}

void TestMarkdownViewerJs::testCrossCopy_warmViewerImage() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QDir root(dir.path());
  QVERIFY(root.mkpath(QStringLiteral("vx_assets/id")));
  QVERIFY(root.mkpath(QStringLiteral("notes/vx_assets/id")));
  const auto relative = QStringLiteral("vx_assets/id/photo.jpg");
  QImage image(3, 2, QImage::Format_RGB32);
  image.fill(Qt::red);
  QVERIFY(image.save(dir.filePath(relative))); // Decoy beside the viewer template.
  image.fill(Qt::blue);
  QFile jpeg(dir.filePath(QStringLiteral("notes/") + relative));
  QVERIFY(image.save(jpeg.fileName()));
  QVERIFY(jpeg.open(QIODevice::ReadOnly));

  QJsonObject result;
  runCrossCopyScript(QStringLiteral(R"JS(
const templateUrl = document.baseURI;
const base = document.head.appendChild(document.createElement('base'));
const html = '<p>before</p><figure><img src="vx_assets/id/photo.jpg"></figure><p>after</p>';
let result;
const copy = new CrossCopy({setCrossCopyTargets() {}, setCrossCopyResult(id, stamp, html) {result = html;}});
async function copyWithBase(target, href, selection = html) {
    base.href = href;
    await copy.crossCopy(1, 2, target, templateUrl, selection);
    return new DOMParser().parseFromString(result, 'text/html');
}
const noteUrl = new URL('notes/note.md', templateUrl).href;
const results = {};
for (const target of ['WeChat Public Account Editor', 'Evernote', 'No Background',
                      'OneNote', 'Microsoft Word', 'Raw HTML']) {
    const inert = await copyWithBase(target, 'about:blank');
    const note = await copyWithBase(target, noteUrl);
    results[target] = {inert: inert.querySelector('img').getAttribute('src'),
                       src: note.querySelector('figure img').getAttribute('src'),
                       text: note.body.textContent};
}
const unchanged = ['https://example.invalid/a.png', 'http://example.invalid/b.png',
                   '//example.invalid/c.png', 'blob:null/a%20b', 'data:image/png;base64,AA==',
                   ' ', null, 'http://[', 'bad%zz.jpg'];
const images = unchanged.map(src => src === null ? '<img>' : `<img src="${src}">`).join('');
const local = '<img src="local%20\u56fe\u7247.PNG">';
const encoded = await copyWithBase('OneNote', noteUrl, local);
window.vxcore = {os: 'Windows'};
const windows = await copyWithBase('Microsoft Word', noteUrl, images + local);
const sources = Array.from(windows.images, img => img.getAttribute('src'));
return {results, encoded: encoded.images[0].getAttribute('src'), windows: sources.pop(),
        preserved: unchanged.every((src, i) => sources[i] === src)};
)JS"),
                     QUrl::fromLocalFile(dir.filePath(QStringLiteral("viewer.html"))), result);
  const auto results = result.value(QStringLiteral("results")).toObject();
  const auto embedded =
      QStringLiteral("data:image/jpeg;base64,") + QString::fromLatin1(jpeg.readAll().toBase64());
  const auto fileUrl = QUrl::fromLocalFile(jpeg.fileName()).toString(QUrl::FullyEncoded);
  const auto check = [&](const QString &p_target, const QString &p_expected) {
    const auto copied = results.value(p_target).toObject();
    QCOMPARE(copied.value(QStringLiteral("inert")).toString(), relative);
    QCOMPARE(copied.value(QStringLiteral("src")).toString(), p_expected);
    QCOMPARE(copied.value(QStringLiteral("text")).toString(), QStringLiteral("beforeafter"));
  };
  check(QStringLiteral("WeChat Public Account Editor"), embedded);
  check(QStringLiteral("Evernote"), embedded);
  check(QStringLiteral("No Background"), fileUrl);
  check(QStringLiteral("OneNote"), fileUrl);
  check(QStringLiteral("Microsoft Word"), fileUrl);
  check(QStringLiteral("Raw HTML"), relative);
  const auto local = QUrl::fromLocalFile(dir.filePath(QString::fromUtf8("notes/local 图片.PNG")));
  QCOMPARE(result.value(QStringLiteral("encoded")).toString(), local.toString(QUrl::FullyEncoded));
  QCOMPARE(result.value(QStringLiteral("windows")).toString(), local.toString(QUrl::EncodeSpaces));
  QVERIFY(result.value(QStringLiteral("preserved")).toBool());
}

void TestMarkdownViewerJs::testCrossCopy_svgImages_data() {
  testCrossCopy_localImages_data();
  QTest::newRow("generic-rule") << QStringLiteral("SVG only");
}

void TestMarkdownViewerJs::testCrossCopy_svgImages() {
  QFETCH(QString, target);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray svg =
      "<svg xmlns='http://www.w3.org/2000/svg' width='40' height='20' "
      "id='graph-svg' viewBox='0 0 40 20'><rect width='40' height='20' fill='#115599'/></svg>";
  QFile svgFile(dir.filePath(QStringLiteral("local.svg")));
  QVERIFY(svgFile.open(QIODevice::WriteOnly));
  QCOMPARE(svgFile.write(svg), svg.size());
  svgFile.close();
  const QJsonObject fixtures{{QStringLiteral("target"), target},
                             {QStringLiteral("data"), QStringLiteral("data:image/svg+xml;base64,") +
                                                          QString::fromLatin1(svg.toBase64())}};
  QJsonObject result;
  runCrossCopyScript(
      QStringLiteral("const fixtures = %1;\n")
              .arg(QString::fromUtf8(QJsonDocument(fixtures).toJson(QJsonDocument::Compact))) +
          QStringLiteral(R"JS(
document.body.innerHTML = '<div id="content" style="color:rgb(17,85,153)">'
  + '<div id="graph"><svg id="graph-svg" width="120" height="60" viewBox="0 0 120 60">'
  + '<title>Graph title</title><rect width="120" height="60" fill="currentColor"/>'
  + '<foreignObject x="10" y="10" width="90" height="35">'
  + '<div xmlns="http://www.w3.org/1999/xhtml" style="background:rgb(230,40,30);width:80px;height:25px">'
  + 'Graph<br>label</div></foreignObject></svg></div>'
  + '<mjx-container id="math"><svg width="40" height="20" viewBox="0 0 40 20" style="vertical-align:-2px">'
  + '<defs><path id="math-glyph" d="M0 0h40v20H0z"/></defs>'
  + '<svg><use href="#math-glyph" fill="currentColor"/></svg></svg>'
  + '<mjx-assistive-mml><math>equation</math></mjx-assistive-mml></mjx-container></div>';
const container = document.getElementById('content');
const original = container.outerHTML;
let result;
const copy = new CrossCopy({contentContainer:container, setCrossCopyTargets() {},
  setCrossCopyResult(id, stamp, html) {result = html;}});
copy.addTarget('SVG only', {rules:[CrossCopy.rule_svgToImage]});
const html = original + '<img id="local" src="local.svg" width="40" height="20">'
  + '<img id="data" src="' + fixtures.data + '">'
  + '<div id="detached" style="color:rgb(17,85,153)"><svg width="40" height="20" viewBox="0 0 40 20">'
  + '<rect width="40" height="20" fill="currentColor"/></svg></div>';
await copy.crossCopy(1, 2, fixtures.target, document.baseURI, html);
const doc = new DOMParser().parseFromString(result, 'text/html');
const images = {};
for (const id of ['graph','math','local','data','detached']) {
  const root = doc.getElementById(id);
  const img = root.tagName === 'IMG' ? root : root.querySelector('img');
  if (!img) { throw new Error('SVG not converted: ' + id); }
  images[id] = {src: img.src, width: img.style.width, height: img.style.height,
                align: img.style.verticalAlign, alt:img.alt};
  // A rich-text destination may discard CSS but must retain the logical image size.
  img.removeAttribute('style');
  images[id].unstyledWidth = img.width;
  images[id].unstyledHeight = img.height;
}
return {images, svgs:doc.querySelectorAll('svg').length,
        mathImages:doc.getElementById('math').querySelectorAll('img').length,
        assistive:doc.querySelectorAll('mjx-assistive-mml').length,
        unchanged:original === container.outerHTML};
)JS"),
      QUrl::fromLocalFile(dir.path() + QLatin1Char('/')), result);
  QCOMPARE(result.value(QStringLiteral("svgs")).toInt(), 0);
  QCOMPARE(result.value(QStringLiteral("mathImages")).toInt(), 1);
  QCOMPARE(result.value(QStringLiteral("assistive")).toInt(), 0);
  QVERIFY(result.value(QStringLiteral("unchanged")).toBool());
  const auto images = result.value(QStringLiteral("images")).toObject();
  for (const auto *id : {"graph", "math", "local", "data", "detached"}) {
    const auto entry = images.value(QLatin1String(id)).toObject();
    const auto data = entry.value(QStringLiteral("src")).toString();
    QVERIFY2(data.startsWith(QStringLiteral("data:image/png;base64,")), qPrintable(data));
    const auto png =
        QByteArray::fromBase64(data.mid(data.indexOf(QLatin1Char(',')) + 1).toLatin1());
    const auto raster = QImage::fromData(png, "PNG");
    const bool graph = QLatin1String(id) == QLatin1String("graph");
    QCOMPARE(raster.size(), graph ? QSize(240, 120) : QSize(80, 40));
    QCOMPARE(entry.value(QStringLiteral("unstyledWidth")).toInt(), graph ? 120 : 40);
    QCOMPARE(entry.value(QStringLiteral("unstyledHeight")).toInt(), graph ? 60 : 20);
    QCOMPARE(raster.pixelColor(2, 2), QColor(17, 85, 153));
    if (graph) {
      // The foreignObject label must be painted, not merely the graph outline.
      QCOMPARE(raster.pixelColor(30, 60), QColor(230, 40, 30));
      QCOMPARE(entry.value(QStringLiteral("alt")).toString(), QStringLiteral("Graph title"));
      QCOMPARE(entry.value(QStringLiteral("width")).toString(), QStringLiteral("120px"));
    }
  }
  QCOMPARE(
      images.value(QStringLiteral("math")).toObject().value(QStringLiteral("align")).toString(),
      QStringLiteral("-2px"));
}

void TestMarkdownViewerJs::testCrossCopy_katexImages_data() {
  QTest::addColumn<QString>("target");
  QTest::addColumn<qreal>("pixelRatio");
  QTest::newRow("wechat-1x") << QStringLiteral("WeChat Public Account Editor") << qreal(1);
  QTest::newRow("wechat-2x") << QStringLiteral("WeChat Public Account Editor") << qreal(2);
  QTest::newRow("evernote-1x") << QStringLiteral("Evernote") << qreal(1);
  QTest::newRow("evernote-2x") << QStringLiteral("Evernote") << qreal(2);
}

void TestMarkdownViewerJs::testCrossCopy_katexImages() {
  QFETCH(QString, target);
  QFETCH(qreal, pixelRatio);
  const QJsonObject fixtures{
      {QStringLiteral("target"), target},
      {QStringLiteral("pixelRatio"), pixelRatio},
      {QStringLiteral("js"), QUrl::fromLocalFile(webDir() + QStringLiteral("/js")).toString()}};
  QJsonObject result;
  runCrossCopyScript(
      QStringLiteral("const fixtures = %1;\n")
              .arg(QString::fromUtf8(QJsonDocument(fixtures).toJson(QJsonDocument::Compact))) +
          QStringLiteral(R"JS(
window.vxOptions = {mathRenderer:'katex'};
Object.defineProperty(window, 'devicePixelRatio', {value:fixtures.pixelRatio});
document.body.innerHTML = '<div id="content" style="width:640px;font:18px Arial;color:rgb(17,85,153)">'
  + '<p id="first">Before <eqn style="color:rgb(180,40,60)"></eqn> After</p>'
  + '<p id="second">Before <eqn style="color:rgb(40,80,180)"></eqn> After</p>'
  + '<section id="display"><eqn></eqn></section></div>';
let html;
window.vxcore = {
  contentContainer:document.getElementById('content'),
  registerWorker(worker) { window.mathWorker = worker; worker.vxcore = this; },
  getWorker(name) { return name === 'math' ? mathWorker : null; },
  setCrossCopyTargets() {}, setCrossCopyResult(id, stamp, result) {html = result;}
};
for (const file of ['vxworker.js', 'mathjax.js']) {
  await new Promise(resolve => Utils.loadScript(fixtures.js + '/' + file, resolve));
}
await mathWorker.initialize();
const formula = String.raw`\frac{\velocity^2+1}{\sqrt{y}}`;
const macros = {'\\velocity':'V'};
mathWorker.renderKatex(document.querySelector('#first eqn'), {text:formula, display:false}, macros);
mathWorker.renderKatex(document.querySelector('#second eqn'), {text:formula, display:false}, macros);
mathWorker.renderKatex(document.querySelector('#display eqn'), {
  text:String.raw`\begin{aligned}\cot\Theta_{max}&=\frac{\sqrt{V^2-v_0^2}}{v_0}\\\Theta_{max}&=\arcsin\sqrt{1-\frac{v_0^2}{V^2}}\end{aligned}`,
  display:true
}, macros);
await mathWorker.waitForMathFonts(vxcore.contentContainer);
const original = vxcore.contentContainer.outerHTML;
const copied = document.createElement('div');
// Reversing identical formulas must still select each formula's own live color/layout.
for (const id of ['second','first','display']) {
  copied.appendChild(document.getElementById(id).cloneNode(true));
}
// Native Chromium copy omits the annotation; it cannot be used to locate or re-render math.
copied.querySelectorAll('annotation').forEach(node => node.remove());
const copy = new CrossCopy(vxcore);
await copy.crossCopy(1, 2, fixtures.target, document.baseURI, copied.innerHTML);
const doc = new DOMParser().parseFromString(html, 'text/html');
const images = [];
for (const id of ['second','first','display']) {
  const root = doc.getElementById(id);
  const img = root.querySelector('img');
  if (!img) {throw new Error('Missing KaTeX image: ' + id);}
  const align = img.style.verticalAlign;
  const tex = id === 'display'
    ? document.querySelector('#display annotation').textContent
    : formula.replace('\\velocity', 'V');
  const delimiter = id === 'display' ? '$$' : '$';
  const preview = await new Promise(resolve =>
    mathWorker.renderText(document.body, delimiter + tex + delimiter, resolve));
  await mathWorker.waitForMathFonts(preview);
  const rect = preview.getBoundingClientRect();
  const previewWidth = Math.ceil(Math.max(rect.width, preview.scrollWidth));
  const previewHeight = Math.ceil(Math.max(rect.height, preview.scrollHeight));
  preview.remove();
  img.removeAttribute('style');
  images.push({src:img.src, width:img.width, height:img.height, align, previewWidth, previewHeight,
    text:root.textContent, parentTag:img.parentElement.tagName,
    count:root.querySelectorAll('img').length});
}
const successUnchanged = original === vxcore.contentContainer.outerHTML;
// Changing the reader width must not shrink the formula by baking page margins into its PNG.
vxcore.contentContainer.style.width = '1280px';
const wideOriginal = vxcore.contentContainer.outerHTML;
await copy.crossCopy(2, 3, fixtures.target, document.baseURI, copied.innerHTML);
const wide = new DOMParser().parseFromString(html, 'text/html');
const widthIndependent = Array.from(wide.querySelectorAll('img')).every((img, index) =>
  img.width === images[index].width && img.height === images[index].height);
const wideUnchanged = wideOriginal === vxcore.contentContainer.outerHTML;
const rasterize = mathWorker.rasterizeHtml;
try {
  mathWorker.rasterizeHtml = () => Promise.reject(new Error('Injected raster failure'));
  await copy.crossCopy(3, 4, fixtures.target, document.baseURI, copied.innerHTML);
} finally {
  mathWorker.rasterizeHtml = rasterize;
}
const rejected = new DOMParser().parseFromString(html, 'text/html');
const rejectedIntact = rejected.querySelectorAll('.katex').length === 3
  && rejected.querySelectorAll('img').length === 0
  && rejected.querySelectorAll('.katex svg').length === copied.querySelectorAll('.katex svg').length;
const unmatched = document.querySelector('#first .katex').cloneNode(true);
// Rerendering invalidates the old clipboard identity, even when another formula looks identical.
mathWorker.renderKatex(document.querySelector('#first eqn'), {text:formula, display:false}, macros);
const beforeFailure = vxcore.contentContainer.outerHTML;
const unmatchedText = unmatched.textContent;
await copy.crossCopy(3, 4, fixtures.target, document.baseURI, unmatched.outerHTML);
const failed = new DOMParser().parseFromString(html, 'text/html');
return {images, fragments:doc.querySelectorAll('.katex, .katex-display, math, svg').length,
  unchanged:successUnchanged && wideUnchanged && beforeFailure === vxcore.contentContainer.outerHTML,
  widthIndependent, rejectedIntact, temporaryWrappers:document.querySelectorAll('.vx-math-raster').length,
  unmatchedText:failed.querySelector('.katex').textContent === unmatchedText,
  unmatchedSvg:failed.querySelectorAll('.katex svg').length === unmatched.querySelectorAll('svg').length,
  unmatchedImages:failed.querySelectorAll('img').length};
)JS"),
      QUrl::fromLocalFile(webDir() + QLatin1Char('/')), result);
  QCOMPARE(result.value(QStringLiteral("fragments")).toInt(), 0);
  QVERIFY(result.value(QStringLiteral("unchanged")).toBool());
  QVERIFY(result.value(QStringLiteral("unmatchedText")).toBool());
  QVERIFY(result.value(QStringLiteral("unmatchedSvg")).toBool());
  QCOMPARE(result.value(QStringLiteral("unmatchedImages")).toInt(), 0);
  QVERIFY(result.value(QStringLiteral("widthIndependent")).toBool());
  QVERIFY(result.value(QStringLiteral("rejectedIntact")).toBool());
  QCOMPARE(result.value(QStringLiteral("temporaryWrappers")).toInt(), 0);
  const auto images = result.value(QStringLiteral("images")).toArray();
  QCOMPARE(images.size(), 3);
  const QColor colors[] = {QColor(40, 80, 180), QColor(180, 40, 60), QColor(17, 85, 153)};
  for (int i = 0; i < images.size(); ++i) {
    const auto entry = images.at(i).toObject();
    QCOMPARE(entry.value(QStringLiteral("count")).toInt(), 1);
    const int width = entry.value(QStringLiteral("width")).toInt();
    const int height = entry.value(QStringLiteral("height")).toInt();
    QCOMPARE(width, entry.value(QStringLiteral("previewWidth")).toInt());
    QCOMPARE(height, entry.value(QStringLiteral("previewHeight")).toInt());
    const auto data = entry.value(QStringLiteral("src")).toString();
    QVERIFY(data.startsWith(QStringLiteral("data:image/png;base64,")));
    const auto png =
        QByteArray::fromBase64(data.mid(data.indexOf(QLatin1Char(',')) + 1).toLatin1());
    const auto raster = QImage::fromData(png, "PNG");
    QCOMPARE(raster.size(), QSize(qRound(width * 2 * pixelRatio), qRound(height * 2 * pixelRatio)));
    QColor ink;
    QRect inkBounds;
    for (int y = 0; y < raster.height(); ++y) {
      for (int x = 0; x < raster.width(); ++x) {
        const auto color = raster.pixelColor(x, y);
        if (color.alpha() > 32) {
          inkBounds |= QRect(x, y, 1, 1);
        }
        if (!ink.isValid() && color.alpha() == 255) {
          ink = color;
        }
      }
    }
    // Preview padding leaves glyphs intact instead of cropping fractions and radicals.
    QVERIFY(inkBounds.left() > 0 && inkBounds.top() > 0);
    QVERIFY(inkBounds.right() < raster.width() - 1 && inkBounds.bottom() < raster.height() - 1);
    // Font antialiasing/unpremultiplication can round channels by a few levels.
    QVERIFY(ink.isValid());
    QVERIFY(qAbs(ink.red() - colors[i].red()) <= 3);
    QVERIFY(qAbs(ink.green() - colors[i].green()) <= 3);
    QVERIFY(qAbs(ink.blue() - colors[i].blue()) <= 3);
    if (i < 2) {
      QCOMPARE(entry.value(QStringLiteral("text")).toString(), QStringLiteral("Before  After"));
      QVERIFY(entry.value(QStringLiteral("align")).toString().endsWith(QStringLiteral("px")));
    } else {
      QCOMPARE(entry.value(QStringLiteral("parentTag")).toString(), QStringLiteral("DIV"));
    }
  }
}

void TestMarkdownViewerJs::setup(QJSEngine &p_engine, bool p_initializedAtChannel) {
  QString err;
  const QString src = readFile(webDir() + QStringLiteral("/js/markdownviewer.js"), &err);
  QVERIFY2(err.isEmpty(), qPrintable(err));

  auto res = p_engine.evaluate(prelude(p_initializedAtChannel));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));

  res = p_engine.evaluate(src, QStringLiteral("markdownviewer.js"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
}

void TestMarkdownViewerJs::setupHeadingFolding(QJSEngine &p_engine) {
  QString err;
  const QString src = readFile(webDir() + QStringLiteral("/js/nodelinemapper.js"), &err);
  QVERIFY2(err.isEmpty(), qPrintable(err));

  auto res = p_engine.evaluate(foldingPrelude());
  QVERIFY2(!res.isError(), qPrintable(res.toString()));

  res = p_engine.evaluate(src + QStringLiteral("\nwindow.__NodeLineMapper = NodeLineMapper;"
                                               "\nwindow.__HeadingFolding = HeadingFolding;"),
                          QStringLiteral("nodelinemapper.js"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
}

void TestMarkdownViewerJs::setupSectionNumber(QJSEngine &p_engine) {
  setupHeadingFolding(p_engine);
  auto res = p_engine.evaluate(
      QStringLiteral("var navigator = { appVersion: 'Win' }; var vxOptions = {};"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));

  QString err;
  QString source;
  for (const auto &name : {QStringLiteral("eventemitter.js"), QStringLiteral("vxcore.js"),
                           QStringLiteral("markdownviewercore.js"), QStringLiteral("vxworker.js"),
                           QStringLiteral("sectionnumber.js")}) {
    source += readFile(webDir() + QStringLiteral("/js/") + name, &err) + QLatin1Char('\n');
    QVERIFY2(err.isEmpty(), qPrintable(err));
  }
  res = p_engine.evaluate(source, QStringLiteral("sectionnumber.js"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));

  res = p_engine.evaluate(QStringLiteral(R"JS(
var __sectionNumber = vxcore.getWorker('sectionnumber');
var __container, __sectionHeadings;
function __makeSectionFixture(rows) {
  document.body = new Element('body');
  __container = add(document.body, 'div', 'vx-content');
  add(__container, 'p', '', 'Prose before the first heading');
  __sectionHeadings = [];
  rows.forEach(function(row) {
    // Gap-fillers and invalid levels are C++ records, not DOM headings.
    if (row[2] || row[0] <= 0) { return; }
    __sectionHeadings.push(add(__container, 'h' + row[0],
                              'heading-' + __sectionHeadings.length, row[1]));
  });
  vxcore.contentContainer = __container;
}
function __sectionNames() {
  return __sectionHeadings.map(function(heading) { return heading.textContent; });
}
)JS"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
}

void TestMarkdownViewerJs::setupMath(QWebEnginePage &p_page) {
  QSignalSpy loaded(&p_page, &QWebEnginePage::loadFinished);
  p_page.setHtml(QStringLiteral("<!doctype html><html><body><iframe width='640' height='480' "
                                "srcdoc=\"<!doctype html><html><body><div id='content'>"
                                "<eq class='tex-to-render'>$a+b$</eq></div><div id='preview'></div>"
                                "</body></html>\"></iframe></body></html>"),
                 QUrl::fromLocalFile(webDir() + QLatin1Char('/')));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 10000);
  QVERIFY(loaded.first().first().toBool());
  QString source = QStringLiteral(R"JS(
window.vxOptions = {mathRenderer: 'katex'};
window.mathInit = {passes: 0, results: [], scriptReady: false, styleReady: false};
window.vxcore = {
  contentContainer: document.getElementById('content'),
  getWorker() { return {getCodeNodes() { return []; }}; },
  registerWorker(worker) { window.mathWorker = worker; worker.vxcore = this; },
  finishWorker() { ++mathInit.passes; }
};
)JS");
  QString error;
  for (const auto *name : {"utils.js", "vxworker.js", "mathjax.js"}) {
    source += readFile(webDir() + QStringLiteral("/js/") + QLatin1String(name), &error) +
              QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  const QJsonObject assets{
      {QStringLiteral("path"), QUrl::fromLocalFile(webDir() + QStringLiteral("/js")).toString()}};
  source += QStringLiteral("mathWorker.scriptFolderPath = %1.path;\n")
                .arg(QString::fromUtf8(QJsonDocument(assets).toJson(QJsonDocument::Compact)));
  source += QStringLiteral(R"JS(
const load = Utils.loadScript;
const get = Utils.httpGet;
Utils.loadScript = (url, callback) => load(url, () => {
  window.releaseMathScript = fail => { if (fail) window.katex = null; callback(); };
  mathInit.scriptReady = true;
});
Utils.httpGet = (url, type, callback) => get(url, type, css => {
  window.releaseMathStyle = fail => callback(fail ? null : css);
  mathInit.styleReady = true;
});
window.startMathRequests = () => {
  vxcore.documentGeneration = 'math-1';
  mathWorker.beginWork(vxcore.documentGeneration);
  mathWorker.render(vxcore.contentContainer, 'tex-to-render');
  for (const text of ['$x$', '$y$']) {
    mathWorker.renderText(document.getElementById('preview'), text, node => mathInit.results.push(node));
  }
};
window.mathInitializationState = () => ({
  passes: mathInit.passes, previews: mathInit.results.length,
  scriptReady: mathInit.scriptReady, styleReady: mathInit.styleReady,
  reading: vxcore.contentContainer.querySelector('annotation')?.textContent || '',
  source: vxcore.contentContainer.textContent,
  formulas: mathInit.results.map(node => node?.querySelector('annotation')?.textContent || ''),
  failed: mathInit.results.every(node => node === null),
  distinct: mathInit.results.length === 2 && mathInit.results[0] !== mathInit.results[1]
});
)JS");
  const QJsonObject script{{QStringLiteral("source"), source}};
  QJsonObject result;
  evaluateNavigation(
      p_page,
      QStringLiteral(
          "const script = document.createElement('script'); script.textContent = %1.source; "
          "document.head.appendChild(script); script.remove(); startMathRequests(); return {};")
          .arg(QString::fromUtf8(QJsonDocument(script).toJson(QJsonDocument::Compact))),
      result);
}

void TestMarkdownViewerJs::evaluateNavigation(QWebEnginePage &p_page, const QString &p_script,
                                              QJsonObject &p_result) {
  const auto script = QStringLiteral("(function() { try {\n%1\n"
                                     "} catch (error) { return {error: String(error) + '\\n' + "
                                     "error.stack}; } })()")
                          .arg(p_script);
  const QJsonObject source{
      {QStringLiteral("source"), QStringLiteral("JSON.stringify(%1)").arg(script)}};
  const auto state = std::make_shared<std::pair<bool, QVariant>>(false, QVariant());
  p_page.runJavaScript(
      QStringLiteral("document.querySelector('iframe').contentWindow.eval(%1.source)")
          .arg(QString::fromUtf8(QJsonDocument(source).toJson(QJsonDocument::Compact))),
      [state](const QVariant &p_value) {
        state->second = p_value;
        state->first = true;
      });
  QTRY_VERIFY_WITH_TIMEOUT(state->first, 10000);
  const auto result = QJsonDocument::fromJson(state->second.toString().toUtf8());
  QVERIFY2(result.isObject(), qPrintable(state->second.toString()));
  p_result = result.object();
  QVERIFY2(!p_result.contains(QStringLiteral("error")),
           qPrintable(p_result.value(QStringLiteral("error")).toString()));
}

void TestMarkdownViewerJs::setupNavigationPage(QWebEnginePage &p_page, bool p_protected) {
  // QWebEnginePage has no QWidget viewport. A same-origin fixed-size frame supplies a
  // real, deterministic CSS viewport without replacing DOM layout or Utils.viewPortRect().
  QSignalSpy loaded(&p_page, &QWebEnginePage::loadFinished);
  p_page.setHtml(QStringLiteral(
      "<!doctype html><html><body><iframe width='640' height='480' style='border:0' "
      "srcdoc=\"<!doctype html><html><head><base href='file:///navigation/current.md'>"
      "<style>html,body{margin:0}#vx-content{position:relative;min-height:1600px}</style>"
      "</head><body><div id='vx-content'></div></body></html>\"></iframe></body></html>"));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 10000);
  QVERIFY(loaded.at(0).at(0).toBool());

  QString error;
  QString script = QStringLiteral("window.vxOptions = {protectedView:%1};\n")
                       .arg(p_protected ? QStringLiteral("true") : QStringLiteral("false"));
  for (const auto *name :
       {"eventemitter.js", "vxcore.js", "vxworker.js", "utils.js", "markdownviewercore.js",
        "imageviewer.js", "xss.min.js", "documentrenderer.js"}) {
    script += readFile(webDir() + QStringLiteral("/js/") + QLatin1String(name), &error) +
              QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  // Scripts are installed after load, so select the container without unrelated preview workers.
  script += QStringLiteral(R"JS(
window.Utils = Utils;
window.vxcore.contentContainer = document.getElementById('vx-content');
window.vxcore.initialized = true;
window.__completedGenerations = [];
window.__protectedLinks = [];
window.__anchors = [];
window.vxcore.nodeLineMapper = {scrollToAnchor: function(anchor) { __anchors.push(anchor); }};
window.vxMarkdownAdapter = {
  setWorkFinished: function(generation) { __completedGenerations.push(generation); },
  activateLink: function(generation, href) { __protectedLinks.push(href); },
  protectedImageUrl: function(src, callback) { window.__finishImage = callback; }
};
return {ready: true};
)JS");
  QJsonObject result;
  evaluateNavigation(p_page, script, result);
  QVERIFY(result.value(QStringLiteral("ready")).toBool());
}

void TestMarkdownViewerJs::renderNavigationDocument(QWebEnginePage &p_page,
                                                    const QString &p_markdown,
                                                    const QString &p_generation, bool p_wait) {
  const auto rendered = vnotex::MarkdownHtmlRenderer::render(p_markdown.toUtf8(), {});
  QVERIFY2(rendered.error.isEmpty(), qPrintable(rendered.error));
  const QJsonObject payload{{QStringLiteral("html"), rendered.html},
                            {QStringLiteral("generation"), p_generation}};
  QJsonObject result;
  evaluateNavigation(
      p_page,
      QStringLiteral("const payload = %1; "
                     "vxcore.setRenderedHtml(payload.html, payload.generation); "
                     "return {submitted: true};")
          .arg(QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact))),
      result);
  if (p_wait) {
    waitForDocument(p_page, p_generation);
  }
}

void TestMarkdownViewerJs::waitForDocument(QWebEnginePage &p_page, const QString &p_generation) {
  QJsonObject result;
  const auto finished = [&]() {
    evaluateNavigation(p_page, QStringLiteral(R"JS(
return {generation: vxcore.documentGeneration, finished: vxcore.numOfOngoingWorkers === 0 &&
  vxcore.pendingData.document === null, completions: __completedGenerations};
)JS"),
                       result);
    return result.value(QStringLiteral("generation")).toString() == p_generation &&
           result.value(QStringLiteral("finished")).toBool();
  };
  QTRY_VERIFY_WITH_TIMEOUT(finished(), 10000);
  int completions = 0;
  for (const auto &value : result.value(QStringLiteral("completions")).toArray()) {
    completions += value.toString() == p_generation;
  }
  QCOMPARE(completions, 1);
}

void TestMarkdownViewerJs::setupPresentationPage(QWebEnginePage &p_page) {
  setupNavigationPage(p_page, true);
  QString error;
  QString source = QStringLiteral(R"JS(
window.__presentationReports = [];
window.__nativeKeys = [];
window.vxMarkdownAdapter.setPresentationState = function(active, error) {
  __presentationReports.push({active, error});
};
window.vxMarkdownAdapter.setKeyPress = function(key) { __nativeKeys.push(key); };
window.vxMarkdownAdapter.setSavedContent = function(generation, head, styles, html, classes) {
  window.__savedPresentationContent = {generation, styles, html, classes};
};
window.vxMarkdownAdapter.onPdfRenderReady = function() { window.__exportReady = true; };
window.vxI18n = {tr: function(key) { return key; }};
)JS");
  for (const auto *name : {"nodelinemapper.js", "easyaccess.js", "vxworker.js",
                           "codeblockactions.js", "reveal/reveal.js", "presentation.js"}) {
    source += readFile(webDir() + QStringLiteral("/js/") + QLatin1String(name), &error) +
              QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  source += QStringLiteral("\nwindow.vxEasyAccess.setupViNavigation();\n");
  QJsonArray styles;
  for (const auto *name : {"js/reveal/reset.css", "js/reveal/reveal.css", "js/reveal/black.css",
                           "css/presentation.css"}) {
    styles.append(readFile(webDir() + QLatin1Char('/') + QLatin1String(name), &error));
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  const QJsonObject assets{{QStringLiteral("source"), source}, {QStringLiteral("styles"), styles}};
  QJsonObject result;
  evaluateNavigation(
      p_page,
      QStringLiteral(R"JS(
const assets = %1;
for (const text of assets.styles) {
  const style = document.createElement('style');
  style.setAttribute('data-vx-presentation-style', '');
  style.media = 'not all';
  style.textContent = text;
  document.head.appendChild(style);
}
const script = document.createElement('script');
script.textContent = assets.source;
document.head.appendChild(script);
script.remove();
return {ready: !!window.vxPresentation};
)JS")
          .arg(QString::fromUtf8(QJsonDocument(assets).toJson(QJsonDocument::Compact))),
      result);
  QVERIFY(result.value(QStringLiteral("ready")).toBool());
}

void TestMarkdownViewerJs::setPresentationActive(QWebEnginePage &p_page, bool p_active,
                                                 bool p_darkTheme) {
  QJsonObject result;
  evaluateNavigation(p_page,
                     QStringLiteral("vxPresentation.setActive(%1, %2); return {requested: true};")
                         .arg(p_active ? QStringLiteral("true") : QStringLiteral("false"),
                              p_darkTheme ? QStringLiteral("true") : QStringLiteral("false")),
                     result);
  const auto update = [&]() {
    evaluateNavigation(p_page, QStringLiteral(R"JS(
const reports = window.__presentationReports;
const last = reports.length ? reports[reports.length - 1] : {};
return {active: vxPresentation.isActive(), ready: !!document.querySelector('#vx-presentation.ready'),
        settled: vxPresentation.session === null, failure: last.error || ''};
)JS"),
                       result);
    return result.value(QStringLiteral("failure")).toString().isEmpty() &&
           (p_active ? result.value(QStringLiteral("ready")).toBool()
                     : result.value(QStringLiteral("settled")).toBool());
  };
  QTRY_VERIFY_WITH_TIMEOUT(update(), 10000);
  QCOMPARE(result.value(QStringLiteral("active")).toBool(), p_active);
}

void TestMarkdownViewerJs::testPresentation_followsThemeAndRestoresReader() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupPresentationPage(page);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
// Presentation must restore the reader even when its colors differ from the deck.
vxcore.contentContainer.innerHTML = '<h2>Theme</h2><p>Text <code>inline</code></p>' +
  '<pre><code>const answer = 42;</code></pre><a href="https://example.com">Link</a>';
document.body.style.backgroundColor = 'rgb(240, 240, 240)';
document.body.style.color = 'rgb(30, 30, 30)';
window.__readerHtmlClass = document.documentElement.getAttribute('class');
window.__readerBodyClass = document.body.getAttribute('class');
window.__readerColorScheme = getComputedStyle(document.documentElement).colorScheme;
return {prepared: true};
)JS"),
                     result);

  for (bool dark : {true, false, true}) {
    setPresentationActive(page, true, dark);
    evaluateNavigation(page, QStringLiteral(R"JS(
const root = document.getElementById('vx-presentation');
return {
  background: getComputedStyle(root).backgroundColor,
  foreground: getComputedStyle(root.querySelector('h2')).color,
  link: getComputedStyle(root.querySelector('a')).color,
  code: getComputedStyle(root.querySelector('pre')).backgroundColor,
  inlineCode: getComputedStyle(root.querySelector('p code')).backgroundColor,
  colorScheme: getComputedStyle(document.documentElement).colorScheme
};
)JS"),
                       result);
    QCOMPARE(result.value(QStringLiteral("background")).toString(),
             dark ? QStringLiteral("rgb(25, 25, 25)") : QStringLiteral("rgb(255, 255, 255)"));
    QCOMPARE(result.value(QStringLiteral("foreground")).toString(),
             dark ? QStringLiteral("rgb(255, 255, 255)") : QStringLiteral("rgb(34, 34, 34)"));
    QCOMPARE(result.value(QStringLiteral("link")).toString(),
             dark ? QStringLiteral("rgb(66, 175, 250)") : QStringLiteral("rgb(42, 118, 221)"));
    const auto codeBackground =
        dark ? QStringLiteral("rgba(255, 255, 255, 0.08)") : QStringLiteral("rgba(0, 0, 0, 0.06)");
    QCOMPARE(result.value(QStringLiteral("code")).toString(), codeBackground);
    QCOMPARE(result.value(QStringLiteral("inlineCode")).toString(), codeBackground);
    QCOMPARE(result.value(QStringLiteral("colorScheme")).toString(),
             dark ? QStringLiteral("dark") : QStringLiteral("light"));
    setPresentationActive(page, false);
    evaluateNavigation(page, QStringLiteral(R"JS(
return {
  restored: document.documentElement.getAttribute('class') === __readerHtmlClass &&
    document.body.getAttribute('class') === __readerBodyClass &&
    getComputedStyle(document.documentElement).colorScheme === __readerColorScheme &&
    getComputedStyle(document.body).backgroundColor === 'rgb(240, 240, 240)' &&
    getComputedStyle(document.body).color === 'rgb(30, 30, 30)'
};
)JS"),
                       result);
    QVERIFY(result.value(QStringLiteral("restored")).toBool());
  }
}

void TestMarkdownViewerJs::testPresentation_groupingAndRestoration() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupPresentationPage(page);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
const content = vxcore.contentContainer;
content.innerHTML = `
<!-- Leading whitespace and comments are not a preamble slide. -->
<h1 id="title">Title</h1><p id="intro">Introduction</p>
<h2 id="parent">Parent <em id="emphasis">heading</em></h2><p>Parent body</p>
<h3 id="child">Child</h3>
<section id="math" class="eqno"><eqn><svg id="equation" viewBox="0 0 20 20">
  <defs><path id="glyph" d="M0 0L10 10"/></defs><use href="#glyph"/></svg></eqn></section>
<div id="diagram" class="vx-mermaid-graph"><svg viewBox="0 0 120 40">
  <text x="4" y="20" fill="#222">Rendered diagram</text></svg></div>
<section id="semantic" data-state="unwanted"><p>User section</p>
  <section id="nested">Nested section</section></section>
<blockquote><h3 id="quote">Quoted heading</h3><p id="quote-body">Quoted body</p></blockquote>
<ul><li><h2 id="list-heading">List heading</h2><p>List body</p></li></ul>
<div class="code-toolbar"><pre><code id="code">one\ntwo\nthree\nfour\nfive</code></pre>
  <div class="toolbar"></div></div>
<p><a id="protected" href="#">Protected notebook link</a></p>
<p><span id="fragment" class="fragment" data-fragment-index="1">Always visible</span></p>
<button id="note-fullscreen" class="enter-fullscreen">Note control</button>
<h4 id="minor">Minor heading</h4><p>Same child slide</p>
<h2 id="second">Second</h2><h3 id="last">Last child</h3>`;
document.body.style.backgroundColor = 'rgb(250, 250, 250)';
document.body.style.padding = '13px';
window.__originalBodyStyle = document.body.getAttribute('style');
window.__folding = new HeadingFolding(content);
__folding.setEnabled(true);
__folding.refresh();
for (const button of content.querySelectorAll('.vx-heading-fold-toggle')) {
  __folding.setExpanded(button, document.getElementById(button.getAttribute('aria-controls')), false);
}
// This fixture already contains enhanced math/diagram DOM. Admit only its
// remaining code-actions pass, with the same token and debt as the live core.
const generation = 'presentation-grouping';
const codeActions = vxcore.getWorker('codeblockactions');
vxcore.documentGeneration = generation;
vxcore.ongoingWorkers = new Set([codeActions.name]);
vxcore.numOfOngoingWorkers = vxcore.ongoingWorkers.size;
codeActions.beginWork(generation);
vxcore.emit('basicMarkdownRendered', generation);
window.__protected = document.getElementById('protected');
vxcore.navigationLinkDestinations.set(__protected, 'private.md#destination');
window.__originalNodes = Array.from(content.querySelectorAll('*'));
window.__originalHtml = content.outerHTML;
window.__originalText = content.textContent;
window.__originalInlineStyles = __originalNodes.map(node => node.style.cssText);
window.__originalBody = document.body.getAttribute('class');
window.__originalRoot = document.documentElement.getAttribute('class');
window.__equation = document.getElementById('equation');
window.__code = document.getElementById('code');
window.__fullscreenRequests = 0;
Element.prototype.requestFullscreen = function() { ++__fullscreenRequests; return Promise.resolve(); };
window.__readerY = 120;
window.scrollTo(0, __readerY);
return {prepared: true};
)JS"),
                     result);
  waitForDocument(page, QStringLiteral("presentation-grouping"));

  // Repetition catches destruction leaks and stale placeholder/section restoration state.
  for (int pass = 0; pass < 2; ++pass) {
    setPresentationActive(page, true);
    evaluateNavigation(page, QStringLiteral(R"JS(
const root = document.getElementById('vx-presentation');
const slides = Array.from(root.querySelector('.slides').children);
const deck = vxPresentation.session.deck;
const child = document.getElementById('child').closest('.vx-presentation-slide');
const header = child.querySelector('.vx-presentation-parent');
vxcore.scrollToAnchor('child');
const collapse = child.querySelector('.vx-collapse-btn');
collapse.click();
const collapsed = child.querySelector('.code-toolbar').classList.contains('vx-collapsed');
collapse.click();
document.getElementById('note-fullscreen').click();
return {
  count: deck.getSlides().length,
  boundaries: slides.map(slide => Array.from(slide.querySelector('.vx-presentation-body').children)
    .find(node => /^H[1-3]$/.test(node.tagName)).id),
  allHorizontal: slides.length === root.querySelectorAll('.slides section').length &&
    root.querySelector('.stack') === null,
  titleIntro: slides[0].classList.contains('vx-presentation-title') && slides[0].contains(document.getElementById('intro')),
  parentText: header.textContent.trim(), parentIds: header.querySelectorAll('[id]').length,
  nestedStay: ['math', 'semantic', 'nested', 'quote', 'list-heading', 'minor']
    .every(id => child.contains(document.getElementById(id))),
  retagged: ['math', 'semantic', 'nested'].every(id => document.getElementById(id).tagName === 'DIV'),
  diagramSurface: getComputedStyle(document.getElementById('diagram')).backgroundColor === 'rgb(250, 250, 250)',
  expanded: !root.querySelector('.vx-heading-fold-content[hidden]'),
  controlsHidden: getComputedStyle(document.getElementById('child').querySelector('button')).display === 'none',
  originalObjects: __equation === document.getElementById('equation') && __code === document.getElementById('code'),
  protectedDestination: vxcore.navigationLinkDestinations.get(document.getElementById('protected')),
  codeAction: collapsed && !child.querySelector('.code-toolbar').classList.contains('vx-collapsed'),
  fragmentVisible: getComputedStyle(document.getElementById('fragment')).visibility === 'visible',
  anchorSlide: deck.getCurrentSlide() === child,
  nativeFullscreenOnly: __fullscreenRequests === 0
};
)JS"),
                       result);
    QCOMPARE(result.value(QStringLiteral("count")).toInt(), 5);
    QCOMPARE(result.value(QStringLiteral("boundaries")).toArray(),
             QJsonArray({QStringLiteral("title"), QStringLiteral("parent"), QStringLiteral("child"),
                         QStringLiteral("second"), QStringLiteral("last")}));
    QCOMPARE(result.value(QStringLiteral("parentText")).toString(),
             QStringLiteral("Parent heading"));
    QCOMPARE(result.value(QStringLiteral("parentIds")).toInt(), 0);
    QCOMPARE(result.value(QStringLiteral("protectedDestination")).toString(),
             QStringLiteral("private.md#destination"));
    for (const auto *key : {"allHorizontal", "titleIntro", "nestedStay", "retagged", "expanded",
                            "controlsHidden", "originalObjects", "codeAction", "fragmentVisible",
                            "diagramSurface", "anchorSlide", "nativeFullscreenOnly"}) {
      QVERIFY2(result.value(QLatin1String(key)).toBool(), key);
    }
    setPresentationActive(page, false);
    evaluateNavigation(page, QStringLiteral(R"JS(
const nodes = Array.from(vxcore.contentContainer.querySelectorAll('*'));
return {
  readerContent: vxcore.contentContainer.textContent === __originalText,
  readerInlineStyles: nodes.every((node, i) => node.style.cssText === __originalInlineStyles[i]),
  readerFolds: Array.from(vxcore.contentContainer.querySelectorAll('.vx-heading-fold-content')).every(node => node.hidden),
  sameNodes: nodes.length === __originalNodes.length && nodes.every((node, i) => node === __originalNodes[i]),
  readerClasses: document.body.getAttribute('class') === __originalBody &&
    document.documentElement.getAttribute('class') === __originalRoot,
  readerStyles: document.body.getAttribute('style') === __originalBodyStyle,
  scroll: window.scrollY === __readerY,
  stylesDisabled: Array.from(document.querySelectorAll('[data-vx-presentation-style]'))
    .every(style => style.media === 'not all'),
  noDeck: !document.getElementById('vx-presentation')
};
)JS"),
                       result);
    for (const auto *key :
         {"readerContent", "readerInlineStyles", "readerFolds", "sameNodes", "readerClasses",
          "readerStyles", "scroll", "stylesDisabled", "noDeck"}) {
      QVERIFY2(result.value(QLatin1String(key)).toBool(), key);
    }
  }

  evaluateNavigation(page, QStringLiteral(R"JS(
vxcore.contentContainer.innerHTML = '<p id="preamble">Preamble</p><h1 id="first">In flow</h1>' +
  '<h3 id="orphan">Orphan</h3><h2 id="parent-two">Parent</h2><h3 id="under-parent">Child</h3>' +
  '<h1 id="reset">Reset ancestry without splitting</h1><h3 id="after-reset">Orphan again</h3>';
return {prepared: true};
)JS"),
                     result);
  setPresentationActive(page, true);
  evaluateNavigation(page, QStringLiteral(R"JS(
const slides = vxPresentation.session.deck.getSlides();
return {count: slides.length,
  preamble: slides[0].contains(document.getElementById('preamble')) && slides[0].contains(document.getElementById('first')),
  noTitle: !document.querySelector('.vx-presentation-title'),
  parents: slides.map(slide => !!slide.querySelector('.vx-presentation-parent')),
  noH1Split: document.getElementById('reset').closest('.vx-presentation-slide') === slides[3]};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("count")).toInt(), 5);
  QCOMPARE(result.value(QStringLiteral("parents")).toArray(),
           QJsonArray({false, false, false, true, false}));
  QVERIFY(result.value(QStringLiteral("preamble")).toBool());
  QVERIFY(result.value(QStringLiteral("noTitle")).toBool());
  QVERIFY(result.value(QStringLiteral("noH1Split")).toBool());
  setPresentationActive(page, false);
}

void TestMarkdownViewerJs::testPresentation_orderedListMarkersNotClipped() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupPresentationPage(page);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
const items = Array.from({length: 12}, (_, i) => `<li>Item ${i + 1}</li>`).join('');
const nestedItems = Array.from({length: 12}, (_, i) => `<li>Nested ${i + 1}</li>`).join('');
vxcore.contentContainer.innerHTML =
  '<h2>Lists</h2>' +
  `<ol id="ol-two-digit">${items}</ol>` +
  `<ul><li>Parent<ol id="ol-nested">${nestedItems}</ol></li></ul>` +
  '<ol id="ol-high-start" start="100000000"><li>Huge start</li></ol>';
return {prepared: true};
)JS"),
                     result);

  setPresentationActive(page, true);
  evaluateNavigation(page, QStringLiteral(R"JS(
const body = document.querySelector('#vx-presentation .vx-presentation-body');
const scale = body.getBoundingClientRect().width / body.clientWidth;
const canvas = document.createElement('canvas');
const ctx = canvas.getContext('2d');
const measureMarker = (li, label) => {
  const cs = getComputedStyle(li);
  ctx.font = `${cs.fontWeight} ${cs.fontSize} ${cs.fontFamily}`;
  return ctx.measureText(label).width;
};
const twoDigitLi = document.querySelector('#ol-two-digit > li:nth-child(10)');
const nestedOl = document.getElementById('ol-nested');
const nestedLi = document.querySelector('#ol-nested > li:nth-child(10)');
const highStartLi = document.querySelector('#ol-high-start > li:first-child');
const bodyLeft = body.getBoundingClientRect().left;
return {
  scale,
  twoDigitGutter: (twoDigitLi.getBoundingClientRect().left - bodyLeft) / scale,
  twoDigitMarker: measureMarker(twoDigitLi, '10. '),
  nestedGutter: (nestedLi.getBoundingClientRect().left - nestedOl.getBoundingClientRect().left) / scale,
  nestedMarker: measureMarker(nestedLi, '10. '),
  highStartGutter: (highStartLi.getBoundingClientRect().left - bodyLeft) / scale,
  highStartMarker: measureMarker(highStartLi, '100000000. ')
};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("scale")).toDouble() > 0.0);
  const double twoDigitGutter = result.value(QStringLiteral("twoDigitGutter")).toDouble();
  const double twoDigitMarker = result.value(QStringLiteral("twoDigitMarker")).toDouble();
  QVERIFY2(twoDigitGutter > twoDigitMarker,
           qPrintable(QStringLiteral("two-digit gutter %1 <= marker %2")
                          .arg(twoDigitGutter)
                          .arg(twoDigitMarker)));
  const double nestedGutter = result.value(QStringLiteral("nestedGutter")).toDouble();
  const double nestedMarker = result.value(QStringLiteral("nestedMarker")).toDouble();
  QVERIFY2(
      nestedGutter > nestedMarker,
      qPrintable(
          QStringLiteral("nested gutter %1 <= marker %2").arg(nestedGutter).arg(nestedMarker)));
  const double highStartGutter = result.value(QStringLiteral("highStartGutter")).toDouble();
  const double highStartMarker = result.value(QStringLiteral("highStartMarker")).toDouble();
  QVERIFY2(highStartGutter > highStartMarker,
           qPrintable(QStringLiteral("high-start gutter %1 <= marker %2")
                          .arg(highStartGutter)
                          .arg(highStartMarker)));

  setPresentationActive(page, false);
  evaluateNavigation(page, QStringLiteral(R"JS(
const highStartOl = document.getElementById('ol-high-start');
return {
  hasStyle: highStartOl.hasAttribute('style'),
  style: highStartOl.getAttribute('style') || '',
  outerHTML: highStartOl.outerHTML
};
)JS"),
                     result);
  QVERIFY2(!result.value(QStringLiteral("hasStyle")).toBool(),
           qPrintable(QStringLiteral("unexpected style: '%1', html: %2")
                          .arg(result.value(QStringLiteral("style")).toString(),
                               result.value(QStringLiteral("outerHTML")).toString())));
}

void TestMarkdownViewerJs::testPresentation_pinnedHeaderScrolling() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupPresentationPage(page);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
const content = vxcore.contentContainer;
content.innerHTML = '<h2 id="parent">Pinned parent</h2><h3 id="child">Long child</h3>' +
  Array.from({length: 80}, (_, i) => '<p>Paragraph ' + i + '</p>').join('') + '<h3 id="next">Next child</h3>';
return {prepared: true};
)JS"),
                     result);
  setPresentationActive(page, true);
  evaluateNavigation(page, QStringLiteral(R"JS(
vxPresentation.scrollToAnchor('child');
const deck = vxPresentation.session.deck;
const slide = deck.getCurrentSlide();
const body = slide.querySelector('.vx-presentation-body');
const header = slide.querySelector('.vx-presentation-parent');
const key = value => document.dispatchEvent(new KeyboardEvent('keydown', {key:value, bubbles:true, cancelable:true}));
const before = header.getBoundingClientRect().top;
key('PageDown');
const pageDown = body.scrollTop > 0 && deck.getCurrentSlide() === slide;
key('End');
const atEnd = Math.abs(body.scrollTop + body.clientHeight - body.scrollHeight) <= 1;
const pinned = Math.abs(header.getBoundingClientRect().top - before) < 0.5;
key('ArrowRight');
const next = deck.getCurrentSlide().contains(document.getElementById('next'));
key('ArrowLeft');
const previous = deck.getCurrentSlide() === slide;
key('Home');
key('ArrowDown');
const down = body.scrollTop > 0 && body.scrollTop < body.scrollHeight - body.clientHeight;
key('Escape');
key('f');
return {pageDown, atEnd, pinned, next, previous, down,
  overflow: body.scrollHeight > body.clientHeight && getComputedStyle(body).overflowY === 'auto',
  usableHeight: body.clientHeight > 300 && header.getBoundingClientRect().bottom <= body.getBoundingClientRect().top + 1,
  blackTheme: getComputedStyle(header.querySelector('h2')).color === 'rgb(255, 255, 255)',
  nativeEscapeOnly: __nativeKeys.length === 1 && __nativeKeys[0] === 27,
  noWebFullscreen: !document.fullscreenElement,
  hashUnchanged: !location.hash};
)JS"),
                     result);
  for (const auto *key :
       {"pageDown", "atEnd", "pinned", "next", "previous", "down", "overflow", "usableHeight",
        "blackTheme", "nativeEscapeOnly", "noWebFullscreen", "hashUnchanged"}) {
    QVERIFY2(result.value(QLatin1String(key)).toBool(), key);
  }
  setPresentationActive(page, false);
}

void TestMarkdownViewerJs::testPresentation_cancellationRenderAndExport() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupPresentationPage(page);
  renderNavigationDocument(page, QStringLiteral("## Only\n\nBody"),
                           QStringLiteral("presentation-1"));
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
window.__originalHtml = vxcore.contentContainer.outerHTML;
vxPresentation.setActive(true, true);
vxPresentation.setActive(false);
return {restoredImmediately: vxcore.contentContainer.outerHTML === __originalHtml && !vxPresentation.isActive()};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("restoredImmediately")).toBool());
  const auto settled = [&]() {
    evaluateNavigation(
        page,
        QStringLiteral("return {settled: vxPresentation.session === null, "
                       "noActiveReport: !__presentationReports.some(report => report.active)};"),
        result);
    return result.value(QStringLiteral("settled")).toBool();
  };
  QTRY_VERIFY_WITH_TIMEOUT(settled(), 10000);
  QVERIFY(result.value(QStringLiteral("noActiveReport")).toBool());

  // A new request must survive the old, canceled initialize() completing later.
  evaluateNavigation(page, QStringLiteral(R"JS(
vxPresentation.setActive(true, true);
vxPresentation.setActive(false);
vxPresentation.setActive(true, true);
return {requested: true};
)JS"),
                     result);
  setPresentationActive(page, true);
  setPresentationActive(page, false);

  evaluateNavigation(page, QStringLiteral(R"JS(
const bundledReveal = window.Reveal;
window.Reveal = undefined;
vxPresentation.setActive(true, true);
window.Reveal = bundledReveal;
const report = __presentationReports[__presentationReports.length - 1];
return {failedClosed: report.active === false && report.error.length > 0 &&
  vxPresentation.session === null && vxcore.contentContainer.outerHTML === __originalHtml};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("failedClosed")).toBool());

  evaluateNavigation(page, QStringLiteral(R"JS(
// Reinstall the native-produced fragment with a new producer token; the real
// protected document installation must finish before presentation can begin.
vxcore.setRenderedHtml(vxcore.contentContainer.innerHTML, 'presentation-deferred');
vxPresentation.setActive(true, true);
const deferred = vxPresentation.isActive() === false;
return {deferred};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("deferred")).toBool());
  setPresentationActive(page, true);
  evaluateNavigation(page, QStringLiteral(R"JS(
vxcore.saveContent(vxcore.documentGeneration);
return {restored: vxcore.contentContainer.outerHTML === __originalHtml,
  html: __savedPresentationContent.html === __originalHtml,
  generation: __savedPresentationContent.generation === vxcore.documentGeneration,
  noPresentationStyles: !__savedPresentationContent.styles.includes('--r-main-font') &&
    __savedPresentationContent.styles.includes('vx-presentation') === false,
  noPresentationClasses: !__savedPresentationContent.classes.includes('vx-presentation'),
  stylesRestored: document.querySelectorAll('[data-vx-presentation-style]').length === 4,
  inactive: !vxPresentation.isActive()};
)JS"),
                     result);
  for (const auto *key : {"restored", "html", "generation", "noPresentationStyles",
                          "noPresentationClasses", "stylesRestored", "inactive"}) {
    QVERIFY2(result.value(QLatin1String(key)).toBool(), key);
  }
  setPresentationActive(page, true);
  evaluateNavigation(page, QStringLiteral(R"JS(
vxcore.prepareForExport({});
return {restoredBeforeExport: !vxPresentation.isActive() && vxcore.contentContainer.outerHTML === __originalHtml};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("restoredBeforeExport")).toBool());
  setPresentationActive(page, true);
  renderNavigationDocument(page, QStringLiteral("## Replacement"), QStringLiteral("presentation-2"),
                           false);
  evaluateNavigation(page, QStringLiteral(R"JS(
return {restoredBeforeRender: !vxPresentation.isActive() && !document.getElementById('vx-presentation'),
  noPlaceholders: !vxcore.contentContainer.innerHTML.includes('vx-presentation')};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("restoredBeforeRender")).toBool());
  QVERIFY(result.value(QStringLiteral("noPlaceholders")).toBool());
  const auto rendered = [&]() {
    evaluateNavigation(page, QStringLiteral(R"JS(
return {finished: vxcore.numOfOngoingWorkers === 0,
  replacement: vxcore.contentContainer.textContent.trim() === 'Replacement',
  noOldContent: document.getElementById('only') === null,
  inactive: vxPresentation.isActive() === false};
)JS"),
                       result);
    return result.value(QStringLiteral("finished")).toBool();
  };
  QTRY_VERIFY_WITH_TIMEOUT(rendered(), 10000);
  QVERIFY(result.value(QStringLiteral("replacement")).toBool());
  QVERIFY(result.value(QStringLiteral("noOldContent")).toBool());
  QVERIFY(result.value(QStringLiteral("inactive")).toBool());
}

void TestMarkdownViewerJs::testPresentation_lazyLoadAndCancellationDuringLoad() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page, false);
  renderNavigationDocument(page, QStringLiteral("## Slide One\n\nBody text"),
                           QStringLiteral("lazy-pres-1"));
  const auto jsDirUrl =
      QUrl::fromLocalFile(webDir() + QStringLiteral("/js/presentation.js")).toString();
  QString error;
  const auto revealSource = readFile(webDir() + QStringLiteral("/js/reveal/reveal.js"), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  const auto presSource = readFile(webDir() + QStringLiteral("/js/presentation.js"), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));

  QJsonObject result;
  const QJsonObject payload{{QStringLiteral("scriptUrl"), jsDirUrl},
                            {QStringLiteral("revealSource"), revealSource},
                            {QStringLiteral("presSource"), presSource}};
  evaluateNavigation(
      page,
      QStringLiteral(R"JS(
const payload = %1;
window.__presentationReports = [];
window.vxMarkdownAdapter.setPresentationState = function(active, error) {
  __presentationReports.push({active, error});
};
window.__pendingScripts = [];
window.__pendingStyles = [];
Utils.loadScript = function(src, cb) { window.__pendingScripts.push({src, cb}); };
Utils.loadStyle = function(href, attrs) {
  const link = document.createElement('link');
  link.rel = 'stylesheet';
  if (attrs) {
    for (const [k, v] of Object.entries(attrs)) { link.setAttribute(k, v); }
  }
  document.head.appendChild(link);
  return new Promise(resolve => window.__pendingStyles.push({href, resolve, link}));
};
// Simulate presentation.js loaded with a real script src URL.
Object.defineProperty(document, 'currentScript', {
  configurable: true,
  get() { return { src: payload.scriptUrl }; }
});
const s = document.createElement('script');
s.textContent = payload.presSource;
document.head.appendChild(s);
s.remove();
delete document.currentScript;

// Enter -> Reveal resolves while CSS is still pending -> cancel -> re-enter.
vxPresentation.setActive(true, true);
const loadingAfterFirst = !!vxPresentation.session && vxPresentation.session.loadingAssets;
const revealTag = document.createElement('script');
revealTag.textContent = payload.revealSource;
document.head.appendChild(revealTag);
revealTag.remove();
__pendingScripts[0].cb();
vxPresentation.setActive(false);
const clearedOnCancel = vxPresentation.session === null;
vxPresentation.setActive(true, true);
const singleAssetLoad = __pendingScripts.length === 1 && __pendingStyles.length === 4;
const stillWaitingOnStyles = !!vxPresentation.session && vxPresentation.session.loadingAssets
  && !document.getElementById('vx-presentation');

// Now resolve styles.
for (const entry of __pendingStyles) { entry.resolve(entry.link); }
return {loadingAfterFirst, clearedOnCancel, singleAssetLoad, stillWaitingOnStyles};
)JS")
          .arg(QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact))),
      result);
  QVERIFY(result.value(QStringLiteral("loadingAfterFirst")).toBool());
  QVERIFY(result.value(QStringLiteral("clearedOnCancel")).toBool());
  QVERIFY(result.value(QStringLiteral("singleAssetLoad")).toBool());
  QVERIFY(result.value(QStringLiteral("stillWaitingOnStyles")).toBool());

  // The re-entered request should now become active once Reveal initializes.
  const auto active = [&]() {
    evaluateNavigation(page, QStringLiteral(R"JS(
return {active: vxPresentation.isActive(), ready: !!document.querySelector('#vx-presentation.ready')};
)JS"),
                       result);
    return result.value(QStringLiteral("active")).toBool() &&
           result.value(QStringLiteral("ready")).toBool();
  };
  QTRY_VERIFY_WITH_TIMEOUT(active(), 10000);
  setPresentationActive(page, false);

  // Partial stylesheet load failure (1 rejects while 3 stay pending) must clean up all
  // pending and late-settling links and require a full reload on retry.
  evaluateNavigation(page, QStringLiteral(R"JS(
for (const el of document.querySelectorAll('[data-vx-presentation-style]')) { el.remove(); }
vxPresentation.assetsLoaded = false;
vxPresentation.assetsPromise = null;
window.__partialStyles = [];
Utils.loadStyle = function(href, attrs) {
  const link = document.createElement('link');
  link.rel = 'stylesheet';
  if (attrs) {
    for (const [k, v] of Object.entries(attrs)) { link.setAttribute(k, v); }
  }
  document.head.appendChild(link);
  return new Promise((resolve, reject) => {
    window.__partialStyles.push({href, link, resolve, reject});
  });
};
vxPresentation.setActive(true, true);
const fourPending = window.__partialStyles.length === 4;
// Reject the first stylesheet while the other 3 are still pending.
window.__partialStyles[0].link.remove();
window.__partialStyles[0].reject(new Error('CSS load failed: ' + window.__partialStyles[0].href));
return {fourPending};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("fourPending")).toBool());
  const auto failed = [&]() {
    evaluateNavigation(page, QStringLiteral(R"JS(
const last = __presentationReports[__presentationReports.length - 1] || {};
return {
  failed: last.active === false && typeof last.error === 'string' && last.error.includes('CSS load failed'),
  settled: vxPresentation.session === null,
  notLoaded: !vxPresentation.assetsLoaded,
  noLinks: document.querySelectorAll('[data-vx-presentation-style]').length === 0
};
)JS"),
                       result);
    return result.value(QStringLiteral("failed")).toBool();
  };
  QTRY_VERIFY_WITH_TIMEOUT(failed(), 10000);
  QVERIFY(result.value(QStringLiteral("settled")).toBool());
  QVERIFY(result.value(QStringLiteral("notLoaded")).toBool());
  QVERIFY(result.value(QStringLiteral("noLinks")).toBool());

  // Settle the 3 previously pending stylesheets late; they must not remain attached or mark ready,
  // and re-entering must reload all 4 stylesheets before activating.
  evaluateNavigation(page, QStringLiteral(R"JS(
for (let i = 1; i < window.__partialStyles.length; ++i) {
  window.__partialStyles[i].resolve(window.__partialStyles[i].link);
}
window.__retryStyles = [];
Utils.loadStyle = function(href, attrs) {
  const link = document.createElement('link');
  link.rel = 'stylesheet';
  if (attrs) {
    for (const [k, v] of Object.entries(attrs)) { link.setAttribute(k, v); }
  }
  document.head.appendChild(link);
  return new Promise((resolve) => window.__retryStyles.push({href, link, resolve}));
};
vxPresentation.setActive(true, true);
const reloadedAllFour = window.__retryStyles.length === 4;
const waitingOnRetry = !!vxPresentation.session && vxPresentation.session.loadingAssets
  && !document.getElementById('vx-presentation');
for (const entry of window.__retryStyles) { entry.resolve(entry.link); }
return {reloadedAllFour, waitingOnRetry};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("reloadedAllFour")).toBool());
  QVERIFY(result.value(QStringLiteral("waitingOnRetry")).toBool());
  QTRY_VERIFY_WITH_TIMEOUT(active(), 10000);
  setPresentationActive(page, false);
}

void TestMarkdownViewerJs::testMarkJs_lazyLoadCoalescingAndClear() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page, false);
  renderNavigationDocument(page, QStringLiteral("alpha beta gamma alpha"),
                           QStringLiteral("lazy-mark-1"));
  const auto markJsUrl = QUrl::fromLocalFile(webDir() + QStringLiteral("/js/markjs.js")).toString();
  QString error;
  const auto markJsSource = readFile(webDir() + QStringLiteral("/js/markjs.js"), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  const auto markLibSource = readFile(webDir() + QStringLiteral("/js/mark.js/mark.min.js"), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));

  QJsonObject result;
  const QJsonObject payload{{QStringLiteral("scriptUrl"), markJsUrl},
                            {QStringLiteral("markJsSource"), markJsSource},
                            {QStringLiteral("markLibSource"), markLibSource}};
  evaluateNavigation(
      page,
      QStringLiteral(R"JS(
const payload = %1;
window.__findResults = [];
window.__loadCalls = [];
Utils.loadScript = function(src, cb) { window.__loadCalls.push({src, cb}); };
vxcore.showFindResult = function(texts, total, idx) {
  __findResults.push({texts, total, idx});
};
Object.defineProperty(document, 'currentScript', {
  configurable: true,
  get() { return { src: payload.scriptUrl }; }
});
const s = document.createElement('script');
s.textContent = payload.markJsSource;
document.head.appendChild(s);
s.remove();
delete document.currentScript;

const searcher = new MarkJs(vxcore, vxcore.contentContainer);
// Empty find must not load mark.min.js.
searcher.findText([], {}, -1);
const loadsAfterEmpty = __loadCalls.length;

// Case 1: find(A) -> find(B) while loading executes B, not A.
searcher.findText(['alpha'], {caseSensitive: false, wholeWordOnly: false, regularExpression: false, findBackward: false}, -1);
searcher.findText(['beta'], {caseSensitive: false, wholeWordOnly: false, regularExpression: false, findBackward: false}, -1);
const loadsCoalesced = __loadCalls.length === 1;

// Case 2: clearCache() then find(gamma) before load finishes executes gamma.
searcher.clearCache();
searcher.findText(['gamma'], {caseSensitive: false, wholeWordOnly: false, regularExpression: false, findBackward: false}, -1);
const stillOneLoad = __loadCalls.length === 1;

// Install real mark.min.js and complete the script load.
const lib = document.createElement('script');
lib.textContent = payload.markLibSource;
document.head.appendChild(lib);
lib.remove();
__loadCalls[0].cb();

return {
  loadsAfterEmpty,
  loadsCoalesced,
  stillOneLoad,
  findResults: __findResults
};
)JS")
          .arg(QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact))),
      result);
  QCOMPARE(result.value(QStringLiteral("loadsAfterEmpty")).toInt(), 0);
  QVERIFY(result.value(QStringLiteral("loadsCoalesced")).toBool());
  QVERIFY(result.value(QStringLiteral("stillOneLoad")).toBool());
  const auto results = result.value(QStringLiteral("findResults")).toArray();
  QCOMPARE(results.size(), 1);
  QCOMPARE(results.at(0).toObject().value(QStringLiteral("texts")).toArray(),
           QJsonArray({QStringLiteral("gamma")}));
  QCOMPARE(results.at(0).toObject().value(QStringLiteral("total")).toInt(), 1);
}

void TestMarkdownViewerJs::testWarmShell_setBaseUrlAndScriptFolderFallback() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page, false);
  QString error;
  const auto markJsSource = readFile(webDir() + QStringLiteral("/js/markjs.js"), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  const auto jsFolderUrl = QUrl::fromLocalFile(webDir() + QStringLiteral("/js")).toString();

  QJsonObject result;
  const QJsonObject payload{{QStringLiteral("markJsSource"), markJsSource},
                            {QStringLiteral("jsFolderUrl"), jsFolderUrl}};
  evaluateNavigation(
      page,
      QStringLiteral(R"JS(
const payload = %1;
// 1. setBaseUrl updates <base href> so relative links and images resolve to the new note dir.
vxcore.setBaseUrl('file:///notes/folder-a/note1.md');
const baseA = document.baseURI;
const resolvedA = new URL('img/pic.png', document.baseURI).href;
vxcore.setBaseUrl('file:///notes/folder-b/note2.md');
const baseB = document.baseURI;
const resolvedB = new URL('img/pic.png', document.baseURI).href;
const baseCount = document.head.querySelectorAll('base').length;

// 2. Inlined scripts (document.currentScript.src === '') fall back to window.vxScriptFolderUrl.
window.vxScriptFolderUrl = payload.jsFolderUrl;
window.__loadedSrcs = [];
Utils.loadScript = function(src, cb) { window.__loadedSrcs.push(src); if (cb) cb(); };
vxcore.showFindResult = function() {};
const s = document.createElement('script');
s.textContent = payload.markJsSource;
document.head.appendChild(s);
s.remove();
const searcher = new MarkJs(vxcore, vxcore.contentContainer);
searcher.findText(['needle'], {caseSensitive: false, wholeWordOnly: false, regularExpression: false, findBackward: false}, -1);
return {baseA, resolvedA, baseB, resolvedB, baseCount, loadedSrcs: window.__loadedSrcs};
)JS")
          .arg(QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact))),
      result);
  QCOMPARE(result.value(QStringLiteral("baseA")).toString(),
           QStringLiteral("file:///notes/folder-a/note1.md"));
  QCOMPARE(result.value(QStringLiteral("resolvedA")).toString(),
           QStringLiteral("file:///notes/folder-a/img/pic.png"));
  QCOMPARE(result.value(QStringLiteral("baseB")).toString(),
           QStringLiteral("file:///notes/folder-b/note2.md"));
  QCOMPARE(result.value(QStringLiteral("resolvedB")).toString(),
           QStringLiteral("file:///notes/folder-b/img/pic.png"));
  QCOMPARE(result.value(QStringLiteral("baseCount")).toInt(), 1);
  const auto loadedSrcs = result.value(QStringLiteral("loadedSrcs")).toArray();
  QCOMPARE(loadedSrcs.size(), 1);
  QCOMPARE(loadedSrcs.at(0).toString(), jsFolderUrl + QStringLiteral("/mark.js/mark.min.js"));
}

void TestMarkdownViewerJs::testNavigation_visibleRectangles_data() {
  QTest::addColumn<qreal>("zoom");
  QTest::newRow("normal") << qreal(1);
  QTest::newRow("125-percent") << qreal(1.25);
  QTest::newRow("150-percent") << qreal(1.5);
}

void TestMarkdownViewerJs::testNavigation_visibleRectangles() {
  QFETCH(qreal, zoom);
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  page.setZoomFactor(zoom);
  setupNavigationPage(page);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
const content = vxcore.contentContainer;
content.innerHTML = `
<a href="duplicate.md" style="position:absolute;left:20px;top:60px;width:100px;height:20px">Later</a>
<a href="duplicate.md" style="position:absolute;left:20px;top:20px;width:100px;height:20px">Earlier</a>
<a href="#destination" style="position:absolute;left:150px;top:20px;width:100px;height:20px">Anchor</a>
<a href="partial.md" style="position:absolute;left:-10px;top:130px;width:50px;height:20px">Partial</a>
<div style="position:absolute;left:40px;top:170px;width:80px;height:20px;overflow:hidden">
  <a href="clipped.md" style="position:absolute;left:-10px;top:10px;width:120px;height:30px">Clipped</a>
  <a href="fully-clipped.md" style="position:absolute;left:0;top:40px">Clipped out</a>
</div>
<div id="wrap-box" style="position:absolute;left:20px;top:230px;width:80px;height:28px;overflow:hidden">
  <div style="position:relative;top:-20px;font:14px/20px monospace">
    <a id="wrapped" href="wrapped.md">one two three four five six seven eight nine ten</a>
  </div>
</div>
<a href="display-hidden.md" style="display:none">Hidden</a>
<div style="visibility:hidden"><a href="visibility-hidden.md">Hidden</a></div>
<div style="opacity:0"><a href="transparent.md">Transparent</a></div>
<details><summary>Folded</summary><a href="folded.md">Folded content</a></details>
<a href="zero.md" style="position:absolute;width:0;height:0">Zero area</a>
<a href="offscreen.md" style="position:absolute;top:1200px">Offscreen</a>
<a href="">Empty</a><a href="#">Empty fragment</a><a href="http://[invalid">Invalid</a>`;
const snapshot = vxcore.getNavigationTargets();
const wrapped = document.getElementById('wrapped');
const clip = document.getElementById('wrap-box').getBoundingClientRect();
const fragments = Array.from(wrapped.getClientRects());
const firstVisible = fragments.find(rect => rect.bottom > clip.top && rect.top < clip.bottom);
return {
  targets: snapshot.targets,
  destinations: snapshot.targets.map(target => vxcore.resolveNavigationTarget(snapshot.snapshot, target.index).href),
  duplicateUrls: [snapshot.targets[0], snapshot.targets[2]].map(target =>
    vxcore.resolveNavigationTarget(snapshot.snapshot, target.index).url),
  firstWrappedFragmentHidden: fragments[0].bottom <= clip.top,
  wrappedRect: {x: Math.max(clip.left, firstVisible.left), y: Math.max(clip.top, firstVisible.top),
                width: Math.min(clip.right, firstVisible.right) - Math.max(clip.left, firstVisible.left),
                height: Math.min(clip.bottom, firstVisible.bottom) - Math.max(clip.top, firstVisible.top)}
};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("destinations")).toArray(),
           QJsonArray::fromStringList({"duplicate.md", "#destination", "duplicate.md", "partial.md",
                                       "clipped.md", "wrapped.md"}));
  QCOMPARE(result.value(QStringLiteral("duplicateUrls")).toArray(),
           QJsonArray::fromStringList(
               {"file:///navigation/duplicate.md", "file:///navigation/duplicate.md"}));
  const auto targets = result.value(QStringLiteral("targets")).toArray();
  QCOMPARE(targets.size(), 6);
  QVERIFY(targets[0].toObject().value(QStringLiteral("index")) !=
          targets[2].toObject().value(QStringLiteral("index")));
  const auto checkRect = [&targets](int p_index, qreal p_x, qreal p_y, qreal p_width,
                                    qreal p_height) {
    const auto target = targets[p_index].toObject();
    QCOMPARE(target.value(QStringLiteral("x")).toDouble(), p_x);
    QCOMPARE(target.value(QStringLiteral("y")).toDouble(), p_y);
    QCOMPARE(target.value(QStringLiteral("width")).toDouble(), p_width);
    QCOMPARE(target.value(QStringLiteral("height")).toDouble(), p_height);
  };
  // CSS coordinates remain unscaled at all web zooms; C++ applies the zoom once.
  checkRect(0, 20, 20, 100, 20);
  checkRect(1, 150, 20, 100, 20);
  checkRect(2, 20, 60, 100, 20);
  checkRect(3, 0, 130, 40, 20);
  checkRect(4, 40, 180, 80, 10);
  QVERIFY(result.value(QStringLiteral("firstWrappedFragmentHidden")).toBool());
  const auto wrapped = result.value(QStringLiteral("wrappedRect")).toObject();
  checkRect(5, wrapped.value(QStringLiteral("x")).toDouble(),
            wrapped.value(QStringLiteral("y")).toDouble(),
            wrapped.value(QStringLiteral("width")).toDouble(),
            wrapped.value(QStringLiteral("height")).toDouble());
}

void TestMarkdownViewerJs::testContextLink_hitTesting_data() {
  QTest::addColumn<qreal>("zoom");
  QTest::newRow("normal") << qreal(1);
  QTest::newRow("125-percent") << qreal(1.25);
  QTest::newRow("150-percent") << qreal(1.5);
}

void TestMarkdownViewerJs::testContextLink_hitTesting() {
  QFETCH(qreal, zoom);
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  page.setZoomFactor(zoom);
  setupNavigationPage(page);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
const content = vxcore.contentContainer;
content.innerHTML = `
<a id="nested" href="sibling%20note.md#beta%20heading" style="position:absolute;left:20px;top:20px;width:140px;height:24px"><span>Nested <em>label</em></span></a>
<a href="#beta%20heading" style="position:absolute;left:190px;top:20px;width:100px;height:24px">Fragment</a>
<a href="https://example.com/note#heading" style="position:absolute;left:20px;top:60px;width:140px;height:24px">External</a>
<a href="http://[invalid" style="position:absolute;left:20px;top:100px;width:140px;height:24px">Invalid</a>
<a href="" style="position:absolute;left:20px;top:140px;width:140px;height:24px">Empty</a>
<a href="#" style="position:absolute;left:20px;top:180px;width:140px;height:24px">Empty fragment</a>
<a href="hidden.md" style="position:absolute;left:20px;top:220px;width:140px;height:24px;visibility:hidden">Hidden</a>
<div style="position:absolute;left:20px;top:260px;opacity:0"><a href="transparent.md">Transparent</a></div>
<div style="position:absolute;left:20px;top:300px;width:60px;height:20px;overflow:hidden">
  <a href="clipped.md" style="position:absolute;left:50px;top:0;width:80px;height:20px">Clipped</a>
</div>
<a href="covered.md" style="position:absolute;left:200px;top:100px;width:100px;height:24px">Covered</a>
<div style="position:absolute;left:200px;top:100px;width:100px;height:24px;background:white">Cover</div>
<div style="position:absolute;left:200px;top:160px;width:80px;font:14px/20px monospace">
  <a id="wrapped-context" href="wrapped.md">one two three four five six</a>
</div>
<a href="  " style="position:absolute;left:20px;top:340px;width:140px;height:24px">Whitespace</a>
<div style="position:absolute;left:20px;top:380px;display:none"><a href="display-hidden.md">Hidden</a></div>`;
document.body.insertAdjacentHTML('beforeend', '<a href="outside.md" style="position:fixed;left:350px;top:20px;width:120px;height:24px">Outside content</a>');
const nested = document.querySelector('#nested em').getBoundingClientRect();
const wrapped = Array.from(document.getElementById('wrapped-context').getClientRects());
const last = wrapped[wrapped.length - 1];
return {
  nested: vxcore.resolveContextLink(nested.left + nested.width / 2, nested.top + nested.height / 2),
  fragment: vxcore.resolveContextLink(200, 30),
  external: vxcore.resolveContextLink(30, 70),
  clipped: vxcore.resolveContextLink(75, 310),
  wrapped: vxcore.resolveContextLink(last.left + last.width / 2, last.top + last.height / 2),
  wrappedLines: wrapped.length,
  rejected: [[30, 110], [30, 150], [30, 190], [30, 230], [30, 270], [100, 310],
    [210, 110], [360, 30], [30, 350], [30, 390], [500, 400], [-1, -1],
    [window.innerWidth + 1, 30], [30, window.innerHeight + 1], [NaN, 30], [30, Infinity],
    ['30', 30]].every(point => vxcore.resolveContextLink(point[0], point[1]) === null)
};
)JS"),
                     result);
  const auto nested = result.value(QStringLiteral("nested")).toObject();
  QCOMPARE(nested.value(QStringLiteral("href")).toString(),
           QStringLiteral("sibling%20note.md#beta%20heading"));
  QCOMPARE(nested.value(QStringLiteral("url")).toString(),
           QStringLiteral("file:///navigation/sibling%20note.md#beta%20heading"));
  const auto fragment = result.value(QStringLiteral("fragment")).toObject();
  QCOMPARE(fragment.value(QStringLiteral("href")).toString(), QStringLiteral("#beta%20heading"));
  QCOMPARE(fragment.value(QStringLiteral("url")).toString(),
           QStringLiteral("file:///navigation/current.md#beta%20heading"));
  QCOMPARE(
      result.value(QStringLiteral("external")).toObject().value(QStringLiteral("url")).toString(),
      QStringLiteral("https://example.com/note#heading"));
  QCOMPARE(
      result.value(QStringLiteral("clipped")).toObject().value(QStringLiteral("href")).toString(),
      QStringLiteral("clipped.md"));
  QVERIFY(result.value(QStringLiteral("wrappedLines")).toInt() > 1);
  QCOMPARE(
      result.value(QStringLiteral("wrapped")).toObject().value(QStringLiteral("href")).toString(),
      QStringLiteral("wrapped.md"));
  QVERIFY(result.value(QStringLiteral("rejected")).toBool());

  evaluateNavigation(page, QStringLiteral(R"JS(
const link = document.getElementById('nested');
link.setAttribute('href', 'changed.md#new');
const changed = vxcore.resolveContextLink(30, 30);
document.querySelector('base').href = 'file:///another/current.md';
const rebased = vxcore.resolveContextLink(30, 30);
link.remove();
return {changed, rebased, removed: vxcore.resolveContextLink(30, 30) === null};
)JS"),
                     result);
  QCOMPARE(
      result.value(QStringLiteral("changed")).toObject().value(QStringLiteral("url")).toString(),
      QStringLiteral("file:///navigation/changed.md#new"));
  QCOMPARE(
      result.value(QStringLiteral("rebased")).toObject().value(QStringLiteral("url")).toString(),
      QStringLiteral("file:///another/changed.md#new"));
  QVERIFY(result.value(QStringLiteral("removed")).toBool());
}

void TestMarkdownViewerJs::testContextLink_protectedDestinations() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page, true);
  renderNavigationDocument(
      page, QStringLiteral(R"MD([Relative](private.md#target) [Fragment](#target%20name)
[External](https://example.com/path)
<a href="file:///private/note.md">File</a>
<a href="javascript:alert(1)">Javascript</a>
<a href="//example.com/path">Network</a>)MD"),
      QStringLiteral("context-protected-1"));
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
window.__contextAt = function(element) {
  const rect = element.getBoundingClientRect();
  return vxcore.resolveContextLink(rect.left + rect.width / 2, rect.top + rect.height / 2);
};
const links = Array.from(vxcore.contentContainer.querySelectorAll('a'));
const relative = links.find(link => link.textContent === 'Relative');
window.__oldContextLink = relative;
const fragment = links.find(link => link.textContent === 'Fragment');
const external = links.find(link => link.textContent === 'External');
const blocked = links.filter(link => ['File', 'Javascript', 'Network'].includes(link.textContent));
const injected = document.createElement('a');
injected.href = 'vxprotected-resource://capability/target';
injected.textContent = 'Unregistered capability';
vxcore.contentContainer.appendChild(injected);
return {relative: __contextAt(relative), fragment: __contextAt(fragment), external: __contextAt(external),
  relativeDomHref: relative.getAttribute('href'), blockedCount: blocked.length,
  blocked: blocked.every(link => __contextAt(link) === null),
  unregistered: __contextAt(injected) === null};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("relativeDomHref")).toString(), QStringLiteral("#"));
  QCOMPARE(
      result.value(QStringLiteral("relative")).toObject().value(QStringLiteral("href")).toString(),
      QStringLiteral("private.md#target"));
  QCOMPARE(
      result.value(QStringLiteral("relative")).toObject().value(QStringLiteral("url")).toString(),
      QStringLiteral("file:///navigation/private.md#target"));
  QCOMPARE(
      result.value(QStringLiteral("fragment")).toObject().value(QStringLiteral("href")).toString(),
      QStringLiteral("#target%20name"));
  QCOMPARE(
      result.value(QStringLiteral("external")).toObject().value(QStringLiteral("href")).toString(),
      QStringLiteral("https://example.com/path"));
  QCOMPARE(result.value(QStringLiteral("blockedCount")).toInt(), 3);
  QVERIFY(result.value(QStringLiteral("blocked")).toBool());
  QVERIFY(result.value(QStringLiteral("unregistered")).toBool());

  renderNavigationDocument(page, QStringLiteral("[New](new.md)"),
                           QStringLiteral("context-protected-2"));
  evaluateNavigation(page, QStringLiteral(R"JS(
const fresh = vxcore.contentContainer.querySelector('a');
const destination = __contextAt(fresh);
vxcore.contentContainer.appendChild(__oldContextLink);
return {destination, stale: __contextAt(__oldContextLink) === null};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("destination"))
               .toObject()
               .value(QStringLiteral("href"))
               .toString(),
           QStringLiteral("new.md"));
  QVERIFY(result.value(QStringLiteral("stale")).toBool());
}

void TestMarkdownViewerJs::testContextLink_renderReadiness() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page, true);
  renderNavigationDocument(page, QStringLiteral("[Initial](initial.md)"),
                           QStringLiteral("context-ready-1"));
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
window.__resolveFirstContextLink = function() {
  const rect = document.querySelector('#vx-content a').getBoundingClientRect();
  return vxcore.resolveContextLink(rect.left + rect.width / 2, rect.top + rect.height / 2);
};
const initial = __resolveFirstContextLink();
vxcore.initialized = false;
const notReady = __resolveFirstContextLink() === null;
vxcore.initialized = true;
const container = vxcore.contentContainer;
vxcore.contentContainer = null;
const noContainer = __resolveFirstContextLink() === null;
vxcore.contentContainer = container;
return {initial, notReady, noContainer};
)JS"),
                     result);
  QCOMPARE(
      result.value(QStringLiteral("initial")).toObject().value(QStringLiteral("href")).toString(),
      QStringLiteral("initial.md"));
  QVERIFY(result.value(QStringLiteral("notReady")).toBool());
  QVERIFY(result.value(QStringLiteral("noContainer")).toBool());

  // Hold real protected rendering, then queue a newer document while its transport is pending.
  renderNavigationDocument(
      page, QStringLiteral("[Held](held.md) ![Held image](data:image/png;base64,AAAA)"),
      QStringLiteral("context-ready-2"), false);
  evaluateNavigation(page, QStringLiteral(R"JS(
return {held: typeof __finishImage === 'function', updating: vxcore.numOfOngoingWorkers > 0,
  rejected: __resolveFirstContextLink() === null};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("held")).toBool());
  QVERIFY(result.value(QStringLiteral("updating")).toBool());
  QVERIFY(result.value(QStringLiteral("rejected")).toBool());
  renderNavigationDocument(page, QStringLiteral("[Replacement](replacement.md#done)"),
                           QStringLiteral("context-ready-3"), false);
  evaluateNavigation(page, QStringLiteral(R"JS(
const result = {pending: vxcore.pendingData.document !== null,
  rejected: __resolveFirstContextLink() === null};
__finishImage('');
return result;
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("pending")).toBool());
  QVERIFY(result.value(QStringLiteral("rejected")).toBool());
  waitForDocument(page, QStringLiteral("context-ready-3"));
  evaluateNavigation(page, QStringLiteral("return {destination: __resolveFirstContextLink()};"),
                     result);
  QCOMPARE(result.value(QStringLiteral("destination"))
               .toObject()
               .value(QStringLiteral("href"))
               .toString(),
           QStringLiteral("replacement.md#done"));
}

void TestMarkdownViewerJs::testNavigation_staleSnapshots() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page);
  renderNavigationDocument(page, QStringLiteral("[Original](sibling.md#first) [Second](#second)"),
                           QStringLiteral("navigation-1"));
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
let snapshot = vxcore.getNavigationTargets();
const initial = vxcore.resolveNavigationTarget(snapshot.snapshot, snapshot.targets[0].index);
const first = document.querySelector('#vx-content a');
first.setAttribute('href', 'changed.md');
const changedHrefRejected = vxcore.resolveNavigationTarget(snapshot.snapshot, snapshot.targets[0].index) === null;
first.setAttribute('href', 'sibling.md#first');
const old = snapshot;
snapshot = vxcore.getNavigationTargets();
const supersededRejected = vxcore.resolveNavigationTarget(old.snapshot, old.targets[0].index) === null;
window.scrollTo(0, 10);
const actualScroll = window.scrollY;
const scrolledRejected = vxcore.resolveNavigationTarget(snapshot.snapshot, snapshot.targets[0].index) === null;
window.scrollTo(0, 0);
snapshot = vxcore.getNavigationTargets();
first.replaceWith(first.cloneNode(true));
const replacementRejected = vxcore.resolveNavigationTarget(snapshot.snapshot, snapshot.targets[0].index) === null;
snapshot = vxcore.getNavigationTargets();
document.querySelector('#vx-content a').remove();
const removedRejected = vxcore.resolveNavigationTarget(snapshot.snapshot, snapshot.targets[0].index) === null;
snapshot = vxcore.getNavigationTargets();
document.querySelector('#vx-content a').style.visibility = 'hidden';
const hiddenRejected = vxcore.resolveNavigationTarget(snapshot.snapshot, snapshot.targets[0].index) === null;
return {initial, changedHrefRejected, supersededRejected, actualScroll, scrolledRejected,
        replacementRejected, removedRejected, hiddenRejected};
)JS"),
                     result);
  QCOMPARE(
      result.value(QStringLiteral("initial")).toObject().value(QStringLiteral("url")).toString(),
      QStringLiteral("file:///navigation/sibling.md#first"));
  QCOMPARE(result.value(QStringLiteral("actualScroll")).toDouble(), 10.0);
  for (const auto *key : {"changedHrefRejected", "supersededRejected", "scrolledRejected",
                          "replacementRejected", "removedRejected", "hiddenRejected"}) {
    QVERIFY2(result.value(QLatin1String(key)).toBool(), key);
  }
  renderNavigationDocument(page, QStringLiteral("[Fresh](replacement.md#target)"),
                           QStringLiteral("navigation-2"));
  evaluateNavigation(page, QStringLiteral(R"JS(
let snapshot = vxcore.getNavigationTargets();
document.querySelector('base').href = 'file:///another/current.md';
const baseChangedRejected = vxcore.resolveNavigationTarget(snapshot.snapshot, snapshot.targets[0].index) === null;
document.querySelector('base').href = 'file:///navigation/current.md';
window.__oldNavigationSnapshot = vxcore.getNavigationTargets();
return {baseChangedRejected};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("baseChangedRejected")).toBool());
  renderNavigationDocument(page, QStringLiteral("[Newest](newest.md)"),
                           QStringLiteral("navigation-3"));
  evaluateNavigation(page, QStringLiteral(R"JS(
const old = __oldNavigationSnapshot;
const fresh = vxcore.getNavigationTargets();
return {rerenderRejected: vxcore.resolveNavigationTarget(old.snapshot, old.targets[0].index) === null,
  freshDestination: vxcore.resolveNavigationTarget(fresh.snapshot, fresh.targets[0].index),
  invalidIndexRejected: vxcore.resolveNavigationTarget(fresh.snapshot, -1) === null
    && vxcore.resolveNavigationTarget(fresh.snapshot, 0.5) === null
    && vxcore.resolveNavigationTarget(fresh.snapshot, fresh.targets.length) === null};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("rerenderRejected")).toBool());
  QVERIFY(result.value(QStringLiteral("invalidIndexRejected")).toBool());
  QCOMPARE(result.value(QStringLiteral("freshDestination"))
               .toObject()
               .value(QStringLiteral("href"))
               .toString(),
           QStringLiteral("newest.md"));
}

void TestMarkdownViewerJs::testAsciiDoc_nativeRangesAndRestrictedJobs() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page);
  QString error;
  QString script = readFile(webDir() + QStringLiteral("/js/nodelinemapper.js"), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  script += QStringLiteral(R"JS(
vxOptions.strictDocument = true;
vxOptions.protectFromXss = false;
const style = document.createElement('style');
style.id = 'vx-syntax-style';
document.head.appendChild(style);
window.requests = [];
window.headings = [];
vxMarkdownAdapter.requestDocumentImage = (generation, id, src) => requests.push({generation, id, src});
vxMarkdownAdapter.setDocumentHeading = (generation, id) => headings.push({generation, id});
vxMarkdownAdapter.setTopLineNumber = () => {};
vxcore.nodeLineMapper = new NodeLineMapper(vxcore, vxcore.contentContainer);
vxcore.getWorker('document').addLangsToSkipHighlight(['typst', 'plantuml', 'mermaid']);
vxcore.setAsciiDoc('<img src="stale.png">', 'stale', 'body{color:red}', [], []);
vxcore.invalidateDocument('stale');
vxcore.setAsciiDoc(`
  <h1 id="cover" class="source-line" data-source-line="0" data-source-line-end="0">Cover</h1>
  <h2 id="forged">False heading</h2>
  <h2 id="native" class="source-line" data-source-line="2" data-source-line-end="2">Real</h2>
  <table class="source-line" data-source-line="3" data-source-line-end="10"><tr>
    <td id="cell" class="source-line" data-source-line="4" data-source-line-end="7">Cell</td>
    <td class="source-line" data-source-line="19" data-source-line-end="3">Bad</td>
  </tr></table>
  <div class="listingblock"><pre><code class="lang-mermaid source-line" data-source-line="14"
    data-source-line-end="16">A &lt; B &amp; C</code></pre></div>
  <pre><code class="lang-typst source-line" data-source-line="21" data-source-line-end="23">forged</code></pre>
  <pre><code class="lang-plantuml">leak</code></pre>
  <div id="vx-content" class="vx-heading-fold-toggle" style="background:url(https://invalid/)">
    <a href="java&Tab;script:alert(1)">unsafe</a><a href="peer.adoc#ok">safe</a>
    <a href="#native">local</a><a href="file:///bad">file</a>
    <img src="missing.png" srcset="https://invalid/" onerror="alert(1)" alt="missing">
    <script>window.evil=true</script><svg onload="alert(2)"></svg><input type="checkbox">
  </div>`, 'fresh', 'pre.vx-codeblock{color:blue}',
  [{id:'cover', line:0, level:1}, {id:'native', line:2, level:2}],
  [{line:14, language:'mermaid', body:'A < B & C'}, {line:21, language:'typst', body:'allowed'}]);
const worker = vxcore.getWorker('document');
worker.resourceReady('stale', requests[0].id, 'data:image/png;base64,YQ==');
worker.resourceReady('stale', requests[1].id, 'data:image/png;base64,YQ==');
const before = vxcore.contentContainer.innerHTML;
worker.resourceReady('fresh', requests[1].id, 'https://invalid/not-authorized');
return {before, requests};
)JS");
  QJsonObject result;
  evaluateNavigation(page, script, result);
  QCOMPARE(result.value(QStringLiteral("requests")).toArray().size(), 2);
  QVERIFY(result.value(QStringLiteral("before")).toString().isEmpty());
  waitForDocument(page, QStringLiteral("fresh"));
  evaluateNavigation(page, QStringLiteral(R"JS(
const root = vxcore.contentContainer;
const mapper = vxcore.nodeLineMapper;
const worker = vxcore.getWorker('document');
const at = line => mapper.binarySearchNodeForLineNumber(root.querySelectorAll('.source-line'), line);
const snap = worker.snapshot();
return {generations:__completedGenerations, ids:mapper.headingIds,
        ranges:[at(0).id,at(3).tagName,at(4).id,at(7).id,at(8).tagName,at(12).tagName],
        matched:worker.getCodeNodes(['mermaid']).map(node => node.textContent),
        forged:worker.getCodeNodes(['plantuml','typst']).length,
        styles:snap.css, body:snap.html,
        unsafe:!!root.querySelector('script,svg,img,input,[style],[onerror],#vx-content,.vx-heading-fold-toggle'),
        links:Array.from(root.querySelectorAll('a[href]'), a => vxcore.navigationLinkDestinations.get(a))};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("generations")).toArray(), QJsonArray{"fresh"});
  QCOMPARE(result.value(QStringLiteral("ids")).toArray(), (QJsonArray{"cover", "native"}));
  QCOMPARE(result.value(QStringLiteral("ranges")).toArray(),
           (QJsonArray{"cover", "TABLE", "cell", "cell", "TABLE", "TABLE"}));
  QCOMPARE(result.value(QStringLiteral("matched")).toArray(), QJsonArray{"A < B & C"});
  QCOMPARE(result.value(QStringLiteral("forged")).toInt(), 0);
  QVERIFY(!result.value(QStringLiteral("unsafe")).toBool());
  QCOMPARE(result.value(QStringLiteral("links")).toArray(),
           (QJsonArray{"peer.adoc#ok", "#native"}));
  QVERIFY(
      result.value(QStringLiteral("styles")).toString().contains(QStringLiteral("vx-codeblock")));
  const auto body = result.value(QStringLiteral("body")).toString();
  QVERIFY(body.contains(QStringLiteral("href=\"peer.adoc#ok\"")));
  QVERIFY(!body.contains(QStringLiteral("https://invalid")));
  QVERIFY(!body.contains(QStringLiteral("<script")));
  evaluateNavigation(page, QStringLiteral(R"JS(
    vxcore.setAsciiDoc('', 'empty', '', [], []);
    return {};
  )JS"),
                     result);
  waitForDocument(page, QStringLiteral("empty"));
  evaluateNavigation(page, QStringLiteral(R"JS(
    return {empty: !vxcore.contentContainer.childNodes.length &&
                   !document.getElementById('vx-syntax-style').textContent};
  )JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("empty")).toBool());
}

void TestMarkdownViewerJs::testNavigation_protectedDestinations() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page, true);
  QJsonObject result;
  renderNavigationDocument(
      page, QStringLiteral(R"MD([Fragment](#target%20name) [Relative](sibling.md#target)
[HTTP](http://example.com/path) [HTTPS](https://example.com/path)
<a href="javascript:alert(1)">Javascript</a>
<a href="data:text/html,blocked">Data</a>
<a href="file:///private/note.md">File</a>
<a href="//example.com/path">Network path</a>
<a href="/absolute.md">Absolute</a>
<a href="mailto:user@example.com">Mail</a>)MD"),
      QStringLiteral("protected-1"));
  evaluateNavigation(page, QStringLiteral(R"JS(
const snapshot = vxcore.getNavigationTargets();
window.__protectedSnapshot = snapshot;
const destinations = snapshot.targets.map(target => vxcore.resolveNavigationTarget(snapshot.snapshot, target.index));
const links = Array.from(vxcore.contentContainer.querySelectorAll('a'));
const fragment = links.find(link => link.textContent === 'Fragment');
const relative = links.find(link => link.textContent === 'Relative');
const relativeDomHref = relative.getAttribute('href');
window.__savedProtectedLink = relative;
const syntheticTrust = [];
relative.addEventListener('click', event => syntheticTrust.push(event.isTrusted), true);
fragment.click();
const syntheticCancelled = !relative.dispatchEvent(new MouseEvent('click', {bubbles:true, cancelable:true}));
const relativeTarget = snapshot.targets.find(target =>
  vxcore.resolveNavigationTarget(snapshot.snapshot, target.index).href === 'sibling.md#target');
relative.setAttribute('href', '#changed');
const tamperedRejected = vxcore.resolveNavigationTarget(snapshot.snapshot, relativeTarget.index) === null;
relative.setAttribute('href', '#');
return {destinations, relativeDomHref, syntheticCancelled, syntheticTrust,
        protectedActivations: __protectedLinks, anchorActivations: __anchors, tamperedRejected,
        forbidden: links.filter(link => !link.hasAttribute('href')).map(link => link.textContent)};
)JS"),
                     result);
  const auto destinations = result.value(QStringLiteral("destinations")).toArray();
  QCOMPARE(destinations.size(), 4);
  QStringList hrefs;
  for (const auto &destination : destinations) {
    hrefs.append(destination.toObject().value(QStringLiteral("href")).toString());
  }
  QCOMPARE(hrefs, (QStringList{"#target%20name", "sibling.md#target", "http://example.com/path",
                               "https://example.com/path"}));
  QCOMPARE(destinations[1].toObject().value(QStringLiteral("url")).toString(),
           QStringLiteral("file:///navigation/sibling.md#target"));
  QCOMPARE(result.value(QStringLiteral("relativeDomHref")).toString(), QStringLiteral("#"));
  QCOMPARE(result.value(QStringLiteral("forbidden")).toArray(),
           QJsonArray::fromStringList(
               {"Javascript", "Data", "File", "Network path", "Absolute", "Mail"}));
  QVERIFY(result.value(QStringLiteral("syntheticCancelled")).toBool());
  QCOMPARE(result.value(QStringLiteral("syntheticTrust")).toArray(), QJsonArray({false}));
  QCOMPARE(result.value(QStringLiteral("protectedActivations")).toArray(), QJsonArray());
  QCOMPARE(result.value(QStringLiteral("anchorActivations")).toArray(), QJsonArray());
  QVERIFY(result.value(QStringLiteral("tamperedRejected")).toBool());

  renderNavigationDocument(page, QStringLiteral("[New document](new.md)"),
                           QStringLiteral("protected-2"));
  evaluateNavigation(page, QStringLiteral(R"JS(
// Even if an old sanitized element is reattached, its original href belongs to the old document.
vxcore.contentContainer.appendChild(__savedProtectedLink);
const snapshot = vxcore.getNavigationTargets();
window.__beforePendingSnapshot = snapshot;
return {
  oldRejected: vxcore.resolveNavigationTarget(__protectedSnapshot.snapshot,
    __protectedSnapshot.targets[0].index) === null,
  hrefs: snapshot.targets.map(target => vxcore.resolveNavigationTarget(snapshot.snapshot, target.index).href)
};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("oldRejected")).toBool());
  QCOMPARE(result.value(QStringLiteral("hrefs")).toArray(), QJsonArray::fromStringList({"new.md"}));

  // Hold the actual protected renderer's image transport while a newer document arrives.
  renderNavigationDocument(
      page, QStringLiteral("[Pending](pending.md) ![Held](data:image/png;base64,AAAA)"),
      QStringLiteral("protected-3"), false);
  evaluateNavigation(page, QStringLiteral(R"JS(
const rendering = vxcore.getNavigationTargets();
const oldRejected = vxcore.resolveNavigationTarget(__beforePendingSnapshot.snapshot,
  __beforePendingSnapshot.targets[0].index) === null;
window.__renderingSnapshot = {oldRejected, targets: rendering.targets};
return {held: typeof __finishImage === 'function'};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("held")).toBool());
  renderNavigationDocument(page, QStringLiteral("[Replacement](replacement.md)"),
                           QStringLiteral("protected-4"), false);
  evaluateNavigation(page, QStringLiteral(R"JS(
const pending = vxcore.getNavigationTargets();
window.__pendingSnapshot = pending;
const result = {oldRejected: __renderingSnapshot.oldRejected,
                renderingTargets: __renderingSnapshot.targets, pendingTargets: pending.targets,
                transportHeld: typeof __finishImage === 'function'};
__finishImage('');
return result;
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("oldRejected")).toBool());
  QVERIFY(result.value(QStringLiteral("transportHeld")).toBool());
  QCOMPARE(result.value(QStringLiteral("renderingTargets")).toArray(), QJsonArray());
  QCOMPARE(result.value(QStringLiteral("pendingTargets")).toArray(), QJsonArray());
  waitForDocument(page, QStringLiteral("protected-4"));
  evaluateNavigation(page, QStringLiteral(R"JS(
const snapshot = vxcore.getNavigationTargets();
return {
  pendingRejected: vxcore.resolveNavigationTarget(__pendingSnapshot.snapshot, 0) === null,
  hrefs: snapshot.targets.map(target => vxcore.resolveNavigationTarget(snapshot.snapshot, target.index).href)
};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("pendingRejected")).toBool());
  QCOMPARE(result.value(QStringLiteral("hrefs")).toArray(),
           QJsonArray::fromStringList({"replacement.md"}));
}

void TestMarkdownViewerJs::testSanitizedUrls_data() {
  QTest::addColumn<QString>("tag");
  QTest::addColumn<QString>("attribute");
  QTest::addColumn<QString>("url");
  QTest::addColumn<QString>("expected");
  const auto blocked = [](const char *name, const char *tag, const char *attribute,
                          const char *url) {
    QTest::newRow(name) << QString::fromLatin1(tag) << QString::fromLatin1(attribute)
                        << QString::fromUtf8(url) << QString();
  };
  const auto allowed = [](const char *name, const char *url, const char *expected) {
    QTest::newRow(name) << QStringLiteral("a") << QStringLiteral("href") << QString::fromUtf8(url)
                        << QString::fromUtf8(expected);
  };
  blocked("plain-script", "a", "href", "javascript:void(window.__urlProbe=42)");
  blocked("named-tab", "a", "href", "java&Tab;script:void(window.__urlProbe=42)");
  blocked("named-newline", "area", "href", "java&NewLine;script:void(0)");
  blocked("named-colon", "audio", "src", "javascript&colon;void(0)");
  blocked("numeric-tab", "img", "src", "java&#9;script:void(0)");
  blocked("hex-newline", "video", "src", "java&#x0a;script:void(0)");
  blocked("encoded-cr", "video", "poster", "java&#13;script:void(0)");
  blocked("leading-controls", "blockquote", "cite", "&#1;&#32;JaVaScRiPt:void(0)");
  blocked("vbscript", "a", "href", "vb&Tab;script:MsgBox(1)");
  blocked("data-link", "a", "href", "d&Tab;ata:text/html,probe");
  blocked("data-html-image", "img", "src", "data:text/html,probe");
  blocked("data-not-image", "img", "src", "data:image/png-not-a-mime,probe");
  blocked("data-image-link", "a", "href", "data:image/png;base64,AA==");
  blocked("data-poster", "video", "poster", "data:image/png;base64,AA==");
  blocked("invalid-url", "a", "href", "http://[invalid");
  allowed("relative-query", "sibling.md?a=1&amp;b=2#part", "sibling.md?a=1&b=2#part");
  allowed("heading", "#part", "#part");
  allowed("file", "file:///navigation/sibling.md", "file:///navigation/sibling.md");
  allowed("https", "https://example.invalid/a?x=1&amp;y=2", "https://example.invalid/a?x=1&y=2");
  allowed("http", "http://example.invalid/", "http://example.invalid/");
  allowed("mail", "mailto:user@example.invalid", "mailto:user@example.invalid");
  allowed("custom", "vnote-test:note/123", "vnote-test:note/123");
  allowed("double-encoded", "java&amp;Tab;script:literal", "java&Tab;script:literal");
  allowed("quote", "notes/a&quot;b.md", "notes/a\"b.md");
  allowed("empty", "", "");
  const auto gif = QStringLiteral("data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///yH5BAE"
                                  "AAAAALAAAAAABAAEAAAIBRAA7");
  QTest::newRow("embedded-raster") << QStringLiteral("img") << QStringLiteral("src") << gif << gif;
  const auto svg = QStringLiteral("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg'"
                                  " width='1' height='1'%3E%3C/svg%3E");
  QTest::newRow("embedded-svg") << QStringLiteral("img") << QStringLiteral("src") << svg << svg;
}

void TestMarkdownViewerJs::testSanitizedUrls() {
  QFETCH(QString, tag);
  QFETCH(QString, attribute);
  QFETCH(QString, url);
  QFETCH(QString, expected);
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral("vxOptions.protectFromXss = true; return {};"), result);
  const auto html =
      QStringLiteral("<%1 id=\"url-probe\" %2=\"%3\"></%1>\n").arg(tag, attribute, url);
  renderNavigationDocument(page, html, QStringLiteral("url-1"));
  const auto check = QStringLiteral(R"JS(
const node = vxcore.contentContainer.querySelector('#url-probe');
const attribute = '%1';
const value = node.getAttribute(attribute);
return {present: node.hasAttribute(attribute), value,
  protocol: value === null ? null : new URL(value, document.baseURI).protocol};
)JS")
                         .arg(attribute);
  evaluateNavigation(page, check, result);
  QVERIFY2(result.value(QStringLiteral("present")).toBool() == !expected.isNull(),
           QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
  if (!expected.isNull()) {
    QCOMPARE(result.value(QStringLiteral("value")).toString(), expected);
  } else {
    QVERIFY(result.value(QStringLiteral("protocol")).isNull());
  }
}

void TestMarkdownViewerJs::testSanitizedUrls_activation() {
  // A positive control proves this real engine executes the same authored URL when
  // protection is off. void keeps successful script execution from replacing the page.
  const auto source = QStringLiteral(
      "<a id=\"url-probe\" href=\"java&Tab;script:void(window.__urlProbe=42)\">Probe</a>");
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page);
  QJsonObject result;
  renderNavigationDocument(page, source, QStringLiteral("url-control"));
  evaluateNavigation(page, QStringLiteral(R"JS(
window.__urlProbe = 0;
vxcore.contentContainer.querySelector('#url-probe').click();
return {};
)JS"),
                     result);
  const auto executed = [&]() {
    evaluateNavigation(page, QStringLiteral("return {marker: window.__urlProbe};"), result);
    return result.value(QStringLiteral("marker")).toInt() == 42;
  };
  QTRY_VERIFY_WITH_TIMEOUT(executed(), 10000);
  evaluateNavigation(page, QStringLiteral("vxOptions.protectFromXss = true; return {};"), result);
  renderNavigationDocument(page, source, QStringLiteral("url-protected"));
  evaluateNavigation(page, QStringLiteral(R"JS(
window.__urlProbe = 0;
window.__urlClickSettled = false;
const node = vxcore.contentContainer.querySelector('#url-probe');
node.click();
setTimeout(() => { window.__urlClickSettled = true; }, 100);
return {hasHref: node.hasAttribute('href')};
)JS"),
                     result);
  QVERIFY(!result.value(QStringLiteral("hasHref")).toBool());
  const auto settled = [&]() {
    evaluateNavigation(
        page,
        QStringLiteral("return {settled: window.__urlClickSettled, marker: window.__urlProbe};"),
        result);
    return result.value(QStringLiteral("settled")).toBool();
  };
  QTRY_VERIFY_WITH_TIMEOUT(settled(), 10000);
  QCOMPARE(result.value(QStringLiteral("marker")).toInt(), 0);

  QWebEnginePage protectedPage(&profile);
  setupNavigationPage(protectedPage, true);
  renderNavigationDocument(protectedPage, source, QStringLiteral("url-encrypted"));
  evaluateNavigation(
      protectedPage,
      QStringLiteral("return {hasHref: "
                     "vxcore.contentContainer.querySelector('#url-probe').hasAttribute('href')};"),
      result);
  QVERIFY(!result.value(QStringLiteral("hasHref")).toBool());
}

void TestMarkdownViewerJs::testCustomAnchors_data() {
  QTest::addColumn<QString>("html");
  QTest::addColumn<QString>("expectedAnchor");
  QTest::addColumn<bool>("block");
  struct Case {
    const char *name;
    const char *html;
    const char *anchor;
  };
  const Case cases[] = {
      {"exported-id", "<a id=\"m3-node-726f6f74\">target</a>", "m3-node-726f6f74"},
      {"allowed-alphabet", "<a id=\"Az_09-x\">target</a>", "Az_09-x"},
      {"link-attributes",
       "<a id=\"m3-node-x\" href=\"#m3-node-y\" title=\"Jump\" target=\"_self\" "
       "onclick=\"alert(1)\">target</a>",
       "m3-node-x"},
      {"former-prefix-only", "<a id=\"m3-node-\">target</a>", "m3-node-"},
      {"empty-id", "<a id=\"\">target</a>", ""},
      {"application-name", "<a id=\"vx-content\">target</a>", ""},
      {"single-digit", "<a id=\"9\">target</a>", "9"},
      {"double-quote", "<a id='anchor\" onclick=\"alert(1)'>target</a>", ""},
      {"single-quote", "<a id=\"anchor'y\">target</a>", ""},
      {"named-entity", "<a id='anchor&quot; onclick=&quot;alert(1)'>target</a>", ""},
      {"numeric-entity", "<a id='anchor&#34; onclick=&#34;alert(1)'>target</a>", ""},
      {"space", "<a id=\"anchor y\">target</a>", ""},
      {"embedded-newline", "<a id=\"anchor\ny\">target</a>", ""},
      {"tab", "<a id=\"anchor\ty\">target</a>", ""},
      {"html-delimiter", "<a id=\"anchor<y\">target</a>", ""},
      {"non-ascii", "<a id=\"中文\">target</a>", "中文"},
      {"other-tag", "<span id=\"anchor\">target</span>", ""},
      {"legacy-name", "<a name=\"anchor\">target</a>", ""},
      {"javascript-link", "<a href=\"javascript:alert(1)\" onclick=\"alert(1)\">target</a>", ""},
      {"data-link", "<a href=\"data:text/html,injected\">target</a>", ""}};
  for (const auto &entry : cases) {
    for (bool block : {false, true}) {
      const QByteArray row = QByteArray(entry.name) + (block ? "-block" : "-inline");
      QTest::newRow(row.constData())
          << QString::fromUtf8(entry.html) << QString::fromUtf8(entry.anchor) << block;
    }
  }
}

void TestMarkdownViewerJs::testCustomAnchors() {
  QFETCH(QString, html);
  QFETCH(QString, expectedAnchor);
  QFETCH(bool, block);
  const bool linkAttributes = html.contains(QStringLiteral("#m3-node-y"));
  if (block) {
    html = QStringLiteral("<div>\n") + html + QStringLiteral("\n</div>\n");
  }
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral("vxOptions.protectFromXss = true; return {};"), result);
  renderNavigationDocument(page, html, QStringLiteral("anchors-1"));
  evaluateNavigation(page, QStringLiteral(R"JS(
const target = vxcore.contentContainer.querySelector('a, span');
return {text: target.textContent, id: target.id, href: target.getAttribute('href'),
  title: target.title, target: target.getAttribute('target'),
  elements: vxcore.contentContainer.querySelectorAll('a, span').length,
  injectedHandler: !!vxcore.contentContainer.querySelector('[onclick], script, img'),
  activeHref: Array.from(vxcore.contentContainer.querySelectorAll('[href]')).some(node =>
    ['javascript:', 'vbscript:', 'data:'].includes(
      new URL(node.getAttribute('href'), document.baseURI).protocol))};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("text")).toString(), QStringLiteral("target"));
  QCOMPARE(result.value(QStringLiteral("elements")).toInt(), 1);
  QVERIFY(!result.value(QStringLiteral("injectedHandler")).toBool());
  QVERIFY(!result.value(QStringLiteral("activeHref")).toBool());
  if (!expectedAnchor.isEmpty()) {
    QCOMPARE(result.value(QStringLiteral("id")).toString(), expectedAnchor);
  }
  if (linkAttributes) {
    QCOMPARE(result.value(QStringLiteral("href")).toString(), QStringLiteral("#m3-node-y"));
    QCOMPARE(result.value(QStringLiteral("title")).toString(), QStringLiteral("Jump"));
    QCOMPARE(result.value(QStringLiteral("target")).toString(), QStringLiteral("_self"));
  }
}

void TestMarkdownViewerJs::testMathHeadings_linkTargets() {
  const auto markdown =
      QStringLiteral("[toc]\n\n```cpp\nstruct CacheEntry {};\n```\n\n"
                     "## 1. $a*b=c$\n\n## 2. $a*b=c$\n\n## $a*b=c$\n\n## Sum $$a+b$$\n\n"
                     "## Plain `code` and **bold** [link][ref]\n\n[ref]: https://example.com");
  const auto headings = vnotex::MarkdownHtmlRenderer::render(markdown.toUtf8(), {}, {}, false);
  QVERIFY2(headings.error.isEmpty(), qPrintable(headings.error));
  const auto expected =
      QJsonArray::fromStringList({"abc", "abc-1", "abc-2", "sum-ab", "plain-code-and-bold-link"});
  QJsonArray copiedAnchors;
  const QList<int> lines{6, 8, 10, 12, 14};
  QCOMPARE(headings.headings.size(), lines.size());
  for (int index = 0; index < lines.size(); ++index) {
    QCOMPARE(headings.headings[index].line, lines[index]);
    copiedAnchors.append(headings.headings[index].anchor);
  }
  QCOMPARE(copiedAnchors, expected);
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral("vxOptions.protectFromXss = true; return {};"), result);
  renderNavigationDocument(page, markdown, QStringLiteral("math-headings"));
  evaluateNavigation(page, QStringLiteral(R"JS(
function targets(selector) {
  return Array.from(vxcore.contentContainer.querySelectorAll(selector), link => link.getAttribute('href').substring(1));
}
return {
  renderedIds: Array.from(vxcore.contentContainer.querySelectorAll('h2'), node => node.id),
  tocTargets: targets('nav a'), permalinkTargets: targets('.vx-header-anchor'),
  inlineMath: vxcore.contentContainer.querySelector('h2 eq').textContent,
  displayMath: vxcore.contentContainer.querySelector('h2 eqn').textContent,
  sourceLines: Array.from(vxcore.contentContainer.querySelectorAll('h2'), node => Number(node.dataset.sourceLine))
};
)JS"),
                     result);
  for (const auto *name : {"renderedIds", "tocTargets", "permalinkTargets"}) {
    QCOMPARE(result.value(QLatin1String(name)).toArray(), expected);
  }
  QCOMPARE(result.value(QStringLiteral("sourceLines")).toArray(), QJsonArray({6, 8, 10, 12, 14}));
  QCOMPARE(result.value(QStringLiteral("inlineMath")).toString(), QStringLiteral("$a*b=c$"));
  QCOMPARE(result.value(QStringLiteral("displayMath")).toString(), QStringLiteral("$$a+b$$"));
}

void TestMarkdownViewerJs::testCmarkMathTableDom_data() {
  QTest::addColumn<bool>("sanitize");
  QTest::newRow("sanitize-off") << false;
  QTest::newRow("sanitize-on") << true;
}

void TestMarkdownViewerJs::testCmarkMathTableDom() {
  QFETCH(bool, sanitize);
  const QByteArray formulas[] = {"$p_1$", "$a\\$b$", "$\\text{</eq><img>}$", "$$\np_1\n$$",
                                 "$$\np_2\n$$"};
  QStringList fragments;
  for (const auto &formula : formulas) {
    const auto rendered = vnotex::MarkdownHtmlRenderer::render(formula, {});
    QVERIFY2(rendered.error.isEmpty(), qPrintable(rendered.error));
    fragments.append(rendered.html);
  }
  const auto tableHtml =
      QStringLiteral("<table><tbody><tr><td colspan=\"2\"><!--vte-md:$p_1$-->%1</td></tr>"
                     "<tr><td>%2</td><td>%3</td></tr>"
                     "<tr><td>%4</td><td>%5</td></tr>"
                     "<tr><td>$literal$</td><td><code>$code$</code></td></tr></tbody></table>")
          .arg(fragments[0], fragments[1], fragments[2], fragments[3], fragments[4]);
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page);
  QJsonObject result;
  evaluateNavigation(page,
                     QStringLiteral("vxOptions.protectFromXss = %1; return {};")
                         .arg(sanitize ? QStringLiteral("true") : QStringLiteral("false")),
                     result);
  // The editor's table HTML passes through the same native producer and DOM installer as a note.
  renderNavigationDocument(page, tableHtml, QStringLiteral("math-table"));
  evaluateNavigation(page, QStringLiteral(R"JS(
const table = vxcore.contentContainer.querySelector('table');
const merged = table.rows[0].cells[0];
const mergedMath = merged.querySelector('eq.tex-to-render');
const escapedDollarMath = table.rows[1].cells[0].querySelector('eq.tex-to-render');
const tagMath = table.rows[1].cells[1].querySelector('eq.tex-to-render');
return {
  tableCount: vxcore.contentContainer.querySelectorAll('table').length,
  rowCellCounts: Array.from(table.rows, row => row.cells.length), colSpan: merged.colSpan,
  mergedText: mergedMath.textContent, escapedDollarText: escapedDollarMath.textContent,
  tagText: tagMath.textContent, tagNodeTypes: Array.from(tagMath.childNodes, node => node.nodeType),
  imageCount: table.querySelectorAll('img').length, inlineCount: table.querySelectorAll('eq').length,
  displayCount: table.querySelectorAll('eqn').length, markedMathCount: table.querySelectorAll('.tex-to-render').length,
  blockText: table.rows[2].cells[0].querySelector('section > eqn.tex-to-render').textContent,
  secondBlockText: table.rows[2].cells[1].querySelector('section > eqn.tex-to-render').textContent,
  literalText: table.rows[3].cells[0].textContent, codeText: table.rows[3].cells[1].querySelector('code').textContent
};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("tableCount")).toInt(), 1);
  QCOMPARE(result.value(QStringLiteral("rowCellCounts")).toArray(), QJsonArray({1, 2, 2, 2}));
  QCOMPARE(result.value(QStringLiteral("colSpan")).toInt(), 2);
  QCOMPARE(result.value(QStringLiteral("mergedText")).toString(), QStringLiteral("$p_1$"));
  QCOMPARE(result.value(QStringLiteral("escapedDollarText")).toString(), QStringLiteral("$a\\$b$"));
  QCOMPARE(result.value(QStringLiteral("tagText")).toString(),
           QStringLiteral("$\\text{</eq><img>}$"));
  QCOMPARE(result.value(QStringLiteral("tagNodeTypes")).toArray(), QJsonArray({3}));
  QCOMPARE(result.value(QStringLiteral("imageCount")).toInt(), 0);
  QCOMPARE(result.value(QStringLiteral("inlineCount")).toInt(), 3);
  QCOMPARE(result.value(QStringLiteral("displayCount")).toInt(), 2);
  QCOMPARE(result.value(QStringLiteral("markedMathCount")).toInt(), 5);
  const QStringList blockTexts{result.value(QStringLiteral("blockText")).toString(),
                               result.value(QStringLiteral("secondBlockText")).toString()};
  for (int index = 0; index < blockTexts.size(); ++index) {
    const auto &text = blockTexts[index];
    // Display guards and TeX content are consumed by the math renderer; whitespace
    // immediately inside the guards is not part of the formula's visible meaning.
    QVERIFY(text.startsWith(QStringLiteral("$$")) && text.endsWith(QStringLiteral("$$")));
    QCOMPARE(text.mid(2, text.size() - 4).trimmed(), QStringLiteral("p_%1").arg(index + 1));
  }
  QCOMPARE(result.value(QStringLiteral("literalText")).toString(), QStringLiteral("$literal$"));
  QCOMPARE(result.value(QStringLiteral("codeText")).toString(), QStringLiteral("$code$"));
}

void TestMarkdownViewerJs::testMathRenderer_exportImages_data() {
  QTest::addColumn<qreal>("pixelRatio");
  QTest::newRow("1x") << qreal(1);
  QTest::newRow("3x") << qreal(3);
}

void TestMarkdownViewerJs::testMathRenderer_exportImages() {
  QFETCH(qreal, pixelRatio);
  const QJsonObject fixtures{
      {QStringLiteral("pixelRatio"), pixelRatio},
      {QStringLiteral("js"), QUrl::fromLocalFile(webDir() + QStringLiteral("/js")).toString()}};
  QJsonObject result;
  runCrossCopyScript(
      QStringLiteral("const fixtures = %1;\n")
              .arg(QString::fromUtf8(QJsonDocument(fixtures).toJson(QJsonDocument::Compact))) +
          QStringLiteral(R"JS(
window.vxOptions = {mathRenderer:'katex'};
Object.defineProperty(window, 'devicePixelRatio', {value:fixtures.pixelRatio});
document.body.innerHTML = '<div id="content" style="width:640px;font:16px/1.5 Arial;color:black">'
  + '<p id="fraction">Before <eqn class="tex-to-render"></eqn> After</p>'
  + '<section id="display"><eqn class="tex-to-render"></eqn></section>'
  + '<p id="slash">Before <eqn class="tex-to-render"></eqn> After</p>'
  + '<p id="nested">Before <eqn class="tex-to-render"></eqn> After</p></div>';
window.vxcore = {
  contentContainer:document.getElementById('content'),
  registerWorker(worker) { window.mathWorker = worker; worker.vxcore = this; }
};
for (const file of ['vxworker.js', 'mathjax.js']) {
  await new Promise(resolve => Utils.loadScript(fixtures.js + '/' + file, resolve));
}
await mathWorker.initialize();
const formulas = [
  {id:'fraction', text:String.raw`\frac{1}{2}`, display:false},
  {id:'display', text:String.raw`\frac{5}{5}`, display:true},
  {id:'slash', text:String.raw`1/2`, display:false},
  {id:'nested', text:String.raw`\frac{1}{\frac{2}{3}}`, display:false}
];
for (const formula of formulas) {
  mathWorker.renderKatex(document.querySelector('#' + formula.id + ' eqn'), formula, {});
}
await mathWorker.waitForMathFonts(vxcore.contentContainer);
// A painted bar and an independent text baseline detect incorrect image offsets.
const marker = document.createElement('span');
marker.style.cssText = 'display:inline-block;width:0;height:0;padding:0;margin:0;vertical-align:baseline';
document.querySelector('#fraction eqn').after(marker);
const bar = document.querySelector('#fraction .frac-line');
bar.style.borderColor = 'rgb(200,40,60)';
const barRect = bar.getBoundingClientRect();
const originalBarOffset = (barRect.top + barRect.bottom) / 2 - marker.getBoundingClientRect().bottom;
await mathWorker.prepareForExport({rasterizeMath:false});
const liveMath = formulas.map(({id}) => {
  const host = document.getElementById(id);
  return {katex:host.querySelectorAll('.katex').length,
    mathml:host.querySelectorAll('.katex-mathml math').length,
    images:host.querySelectorAll('img[data-math-png]').length};
});
await mathWorker.prepareForExport({rasterizeMath:true});
const images = [];
for (const {id} of formulas) {
  const host = document.getElementById(id);
  const image = host.querySelector('img[data-math-png]');
  if (!image) { throw new Error('Missing exported KaTeX image: ' + id); }
  // decode() can wait for a paint frame forever on a hidden WebEngine page.
  await new Promise((resolve, reject) => {
    SvgToImage.loadImage(image.src, {}, error => error ? reject(error) : resolve());
  });
}
// Measure only after every replacement has decoded and the final layout has settled.
for (const {id} of formulas) {
  const host = document.getElementById(id);
  const image = host.querySelector('img[data-math-png]');
  const rect = image.getBoundingClientRect();
  const hostRect = host.getBoundingClientRect();
  images.push({id, src:image.src, count:host.querySelectorAll('img[data-math-png]').length,
    fragments:host.querySelectorAll('.katex, .katex-mathml, math').length,
    top:rect.top, height:rect.height, naturalHeight:image.naturalHeight,
    centerOffset:(rect.left + rect.right - hostRect.left - hostRect.right) / 2});
}
return {liveMath, images, originalBarOffset, baseline:marker.getBoundingClientRect().bottom};
)JS"),
      QUrl::fromLocalFile(webDir() + QLatin1Char('/')), result);
  const auto liveMath = result.value(QStringLiteral("liveMath")).toArray();
  QCOMPARE(liveMath.size(), 4);
  for (const auto &value : liveMath) {
    const auto entry = value.toObject();
    QCOMPARE(entry.value(QStringLiteral("katex")).toInt(), 1);
    QCOMPARE(entry.value(QStringLiteral("mathml")).toInt(), 1);
    QCOMPARE(entry.value(QStringLiteral("images")).toInt(), 0);
  }
  const auto images = result.value(QStringLiteral("images")).toArray();
  QCOMPARE(images.size(), 4);
  for (const auto &value : images) {
    const auto entry = value.toObject();
    const auto id = entry.value(QStringLiteral("id")).toString();
    QCOMPARE(entry.value(QStringLiteral("count")).toInt(), 1);
    QCOMPARE(entry.value(QStringLiteral("fragments")).toInt(), 0);
    const auto data = entry.value(QStringLiteral("src")).toString();
    QVERIFY(data.startsWith(QStringLiteral("data:image/png;base64,")));
    const auto png =
        QByteArray::fromBase64(data.mid(data.indexOf(QLatin1Char(',')) + 1).toLatin1());
    const auto raster = QImage::fromData(png, "PNG");
    QVERIFY2(!raster.isNull(), qPrintable(id));
    QRect inkBounds;
    QRect redBounds;
    for (int y = 0; y < raster.height(); ++y) {
      for (int x = 0; x < raster.width(); ++x) {
        const auto color = raster.pixelColor(x, y);
        if (color.alpha() > 32) {
          inkBounds |= QRect(x, y, 1, 1);
          if (color.red() > 150 && color.green() < 100 && color.blue() < 100) {
            redBounds |= QRect(x, y, 1, 1);
          }
        }
      }
    }
    QVERIFY2(inkBounds.isValid(), qPrintable(id));
    QVERIFY2(inkBounds.left() > 0 && inkBounds.top() > 0 &&
                 inkBounds.right() < raster.width() - 1 && inkBounds.bottom() < raster.height() - 1,
             qPrintable(QStringLiteral("%1: ink [%2,%3..%4,%5] touches raster %6x%7")
                            .arg(id)
                            .arg(inkBounds.left())
                            .arg(inkBounds.top())
                            .arg(inkBounds.right())
                            .arg(inkBounds.bottom())
                            .arg(raster.width())
                            .arg(raster.height())));
    if (id == QStringLiteral("fraction")) {
      QVERIFY(redBounds.isValid());
      QCOMPARE(entry.value(QStringLiteral("naturalHeight")).toInt(), raster.height());
      const auto barOffset = entry.value(QStringLiteral("top")).toDouble() +
                             (redBounds.top() + redBounds.bottom() + 1) / 2.0 *
                                 entry.value(QStringLiteral("height")).toDouble() /
                                 raster.height() -
                             result.value(QStringLiteral("baseline")).toDouble();
      QVERIFY(qAbs(barOffset - result.value(QStringLiteral("originalBarOffset")).toDouble()) <=
              1.5);
    } else if (id == QStringLiteral("display")) {
      QVERIFY(qAbs(entry.value(QStringLiteral("centerOffset")).toDouble()) <= 1.5);
    }
  }
}

void TestMarkdownViewerJs::testMathRenderer_initializationFanout() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupMath(page);
  QJsonObject state;
  const auto update = [&] {
    evaluateNavigation(page, QStringLiteral("return mathInitializationState();"), state);
    return state.value(QStringLiteral("scriptReady")).toBool() &&
           state.value(QStringLiteral("styleReady")).toBool();
  };
  QTRY_VERIFY_WITH_TIMEOUT(update(), 10000);
  QCOMPARE(state.value(QStringLiteral("passes")).toInt(), 0);
  QCOMPARE(state.value(QStringLiteral("previews")).toInt(), 0);
  evaluateNavigation(page, QStringLiteral("releaseMathScript(false); return {};"), state);
  QVERIFY(update());
  QCOMPARE(state.value(QStringLiteral("passes")).toInt(), 0);
  QCOMPARE(state.value(QStringLiteral("previews")).toInt(), 0);
  evaluateNavigation(page, QStringLiteral("releaseMathStyle(false); return {};"), state);
  QTRY_VERIFY_WITH_TIMEOUT((update(), state.value(QStringLiteral("previews")).toInt() == 2 &&
                                          state.value(QStringLiteral("passes")).toInt() == 1),
                           30000);
  QCOMPARE(state.value(QStringLiteral("reading")).toString(), QStringLiteral("a+b"));
  QCOMPARE(state.value(QStringLiteral("formulas")).toArray(), QJsonArray({"x", "y"}));
  QVERIFY(state.value(QStringLiteral("distinct")).toBool());
}

void TestMarkdownViewerJs::testMathRenderer_failedInitializationReleasesPass() {
  for (const bool scriptFails : {true, false}) {
    QWebEngineProfile profile;
    QWebEnginePage page(&profile);
    setupMath(page);
    QJsonObject state;
    const auto update = [&] {
      evaluateNavigation(page, QStringLiteral("return mathInitializationState();"), state);
      return state.value(QStringLiteral("scriptReady")).toBool() &&
             state.value(QStringLiteral("styleReady")).toBool();
    };
    QTRY_VERIFY_WITH_TIMEOUT(update(), 10000);
    evaluateNavigation(page,
                       QStringLiteral("releaseMathScript(%1); releaseMathStyle(%2); return {};")
                           .arg(scriptFails ? QStringLiteral("true") : QStringLiteral("false"),
                                scriptFails ? QStringLiteral("false") : QStringLiteral("true")),
                       state);
    QTRY_VERIFY_WITH_TIMEOUT((update(), state.value(QStringLiteral("previews")).toInt() == 2 &&
                                            state.value(QStringLiteral("passes")).toInt() == 1),
                             10000);
    QVERIFY(state.value(QStringLiteral("failed")).toBool());
    QCOMPARE(state.value(QStringLiteral("source")).toString(), QStringLiteral("$a+b$"));
    evaluateNavigation(
        page,
        QStringLiteral("vxcore.documentGeneration = 'math-2'; "
                       "mathWorker.beginWork(vxcore.documentGeneration); "
                       "mathWorker.render(vxcore.contentContainer, 'tex-to-render'); return {};"),
        state);
    QTRY_VERIFY_WITH_TIMEOUT((update(), state.value(QStringLiteral("passes")).toInt() == 2), 10000);
    QCOMPARE(state.value(QStringLiteral("previews")).toInt(), 2);
  }
}

void TestMarkdownViewerJs::testMathRenderer_ignoresUnrelatedFontReadiness() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  page.setVisible(false);
  QSignalSpy loaded(&page, &QWebEnginePage::loadFinished);
  page.setHtml(QStringLiteral("<!doctype html><html><body><iframe width='640' height='480' "
                              "srcdoc=\"<!doctype html><html><body><div id='content'></div>"
                              "<div id='preview'></div></body></html>\"></iframe></body></html>"),
               QUrl::fromLocalFile(webDir() + QLatin1Char('/')));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 10000);
  QVERIFY(loaded.at(0).at(0).toBool());

  QString source = QStringLiteral(R"JS(
window.vxOptions = {mathRenderer: 'katex'};
window.__mathFontsTest = {started: false, readDone: 0, previewDone: false, exportDone: false};
window.vxcore = {
  contentContainer: document.getElementById('content'),
  registerWorker(worker) { window.mathWorker = worker; worker.vxcore = this; },
  getWorker() { return {getCodeNodes() { return []; }}; },
  finishWorker() { ++__mathFontsTest.readDone; }
};
)JS");
  QString error;
  for (const auto *file : {"utils.js", "vxworker.js", "svg-to-image.js", "mathjax.js"}) {
    source += readFile(webDir() + QStringLiteral("/js/") + QLatin1String(file), &error) +
              QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  const QJsonObject assets{
      {QStringLiteral("path"), QUrl::fromLocalFile(webDir() + QStringLiteral("/js")).toString()}};
  source += QStringLiteral("mathWorker.scriptFolderPath = %1.path;\n")
                .arg(QString::fromUtf8(QJsonDocument(assets).toJson(QJsonDocument::Compact)));
  source += QStringLiteral(R"JS(
(async function() {
  try {
    const forever = new Promise(() => {});
    let release;
    const ownFont = {family: '"KaTeX_Main"', status: 'loading',
                     loaded: new Promise(resolve => { release = resolve; })};
    const unrelatedFont = {family: 'OtherDiagram', status: 'loading', loaded: forever};
    const fonts = document.fonts;
    // Keep native font loading intact; expose controlled waits only at the renderer's API boundary.
    Object.defineProperty(document, 'fonts', {value: {
      ready: forever,
      [Symbol.iterator]() { return [ownFont, unrelatedFont, ...fonts][Symbol.iterator](); }
    }});
    window.releaseMathFont = () => { ownFont.status = 'loaded'; release(); };
    await Promise.all([mathWorker.initialize(), mathWorker.initializeRasterizer()]);
    const equation = document.createElement('eq');
    equation.className = 'tex-to-render'; equation.textContent = '$x^2$';
    vxcore.contentContainer.appendChild(equation);
    vxcore.documentGeneration = 'math-fonts';
    mathWorker.beginWork(vxcore.documentGeneration);
    mathWorker.render(vxcore.contentContainer, 'tex-to-render');
    new Promise(resolve => mathWorker.renderText(document.getElementById('preview'), '$x^2$', resolve))
      .then(node => mathWorker.rasterizeHtml(node, 1))
      .then(raster => new Promise((resolve, reject) => {
        const image = new Image();
        image.onload = () => {
          const canvas = document.createElement('canvas');
          canvas.width = image.naturalWidth; canvas.height = image.naturalHeight;
          const context = canvas.getContext('2d'); context.drawImage(image, 0, 0);
          const pixels = context.getImageData(0, 0, canvas.width, canvas.height).data;
          __mathFontsTest.previewHasInk = pixels.some((value, index) => index % 4 === 3 && value > 0);
          __mathFontsTest.previewDone = true;
          resolve();
        };
        image.onerror = () => reject(new Error('Math preview is not a decodable image'));
        image.src = raster.dataUrl;
      })).catch(error => { __mathFontsTest.error = String(error); });
    __mathFontsTest.started = true;
  } catch (error) { __mathFontsTest.error = String(error); }
})();
)JS");
  const QJsonObject scriptData{{QStringLiteral("source"), source}};
  QJsonObject result;
  evaluateNavigation(
      page,
      QStringLiteral("const script = document.createElement('script');"
                     "script.textContent = %1.source; document.head.appendChild(script);"
                     "script.remove(); return {installed: true};")
          .arg(QString::fromUtf8(QJsonDocument(scriptData).toJson(QJsonDocument::Compact))),
      result);
  auto update = [&]() {
    evaluateNavigation(page, QStringLiteral("return __mathFontsTest;"), result);
    return !result.contains(QStringLiteral("error"));
  };
  QTRY_VERIFY_WITH_TIMEOUT(update() && result.value(QStringLiteral("started")).toBool(), 10000);
  QCOMPARE(result.value(QStringLiteral("readDone")).toInt(), 0);
  QVERIFY(!result.value(QStringLiteral("previewDone")).toBool());
  evaluateNavigation(page, QStringLiteral("releaseMathFont(); return {released: true};"), result);
  QTRY_VERIFY_WITH_TIMEOUT(update() && result.value(QStringLiteral("readDone")).toInt() == 1 &&
                               result.value(QStringLiteral("previewDone")).toBool(),
                           10000);
  QVERIFY(result.value(QStringLiteral("previewHasInk")).toBool());
  evaluateNavigation(page, QStringLiteral(R"JS(
mathWorker.prepareForExport({rasterizeMath: true}).then(() => {
  __mathFontsTest.exportDone = true;
  __mathFontsTest.exported = Boolean(document.querySelector('.tex-to-render img[data-math-png]'));
});
return {exportStarted: true};
)JS"),
                     result);
  QTRY_VERIFY_WITH_TIMEOUT(update() && result.value(QStringLiteral("exportDone")).toBool(), 10000);
  QVERIFY(result.value(QStringLiteral("exported")).toBool());
}

void TestMarkdownViewerJs::testStartup_jointDomChannelBarrier_data() {
  QTest::addColumn<bool>("channelBeforeLoad");
  QTest::newRow("channel-before-dom-load") << true;
  QTest::newRow("dom-load-before-channel") << false;
}

void TestMarkdownViewerJs::testStartup_jointDomChannelBarrier() {
  QFETCH(bool, channelBeforeLoad);
  const auto rendered = vnotex::MarkdownHtmlRenderer::render(
      QByteArray("# Startup heading\n\n- [ ] First task\n\n```text\none\ntwo\nthree\nfour\n```"),
      {});
  QVERIFY2(rendered.error.isEmpty(), qPrintable(rendered.error));
  const QJsonObject config{{QStringLiteral("channelBeforeLoad"), channelBeforeLoad},
                           {QStringLiteral("html"), rendered.html}};
  QString source =
      QStringLiteral(R"JS(
window.__startupConfig = %1;
window.__startupErrors = [];
window.addEventListener('error', event => __startupErrors.push(event.message));
window.vxOptions = {headingFoldingEnabled: true, scrollable: true, protectFromXss: true};
window.vxI18n = {tr: key => key};
window.__startupEvents = [];
window.__headingReports = [];
window.__targetReports = [];
window.__completedGenerations = [];
window.__taskToggles = [];
window.__nativeReadyCount = 0;
window.__jobsBound = false;
window.__startupSignals = {};
function startupSignal(name) {
  const listeners = [];
  const signal = {connect(listener) { listeners.push(listener); },
    emit(...args) { listeners.forEach(listener => listener(...args)); },
    get listenerCount() { return listeners.length; }};
  __startupSignals[name] = signal;
  return signal;
}
window.__startupAdapter = {
  setHeadings(headings, numbered) {
    __headingReports.push({headings, numbered});
    // Publications during construction must not reenter initialization.
    vxcore.tryInitialize();
  },
  setCrossCopyTargets(targets) {
    __targetReports.push(targets);
    vxcore.tryInitialize();
  },
  setReady(ready) {
    if (!ready) { throw new Error('Unexpected non-ready startup'); }
    ++__nativeReadyCount;
    window.__atNativeReady = {
      initialized: vxcore.initialized,
      helpers: !!vxcore.nodeLineMapper && !!vxcore.crossCopyer && !!vxcore.searcher,
      headings: __headingReports.length,
      targets: __targetReports.length,
      jobsBound: __jobsBound,
      signalsConnected: Object.values(__startupSignals).every(signal => signal.listenerCount === 1)
    };
    __startupAdapter.htmlUpdated.emit(__startupConfig.html, 'startup');
  },
  setWorkFinished(generation) { __completedGenerations.push(generation); },
  setWorkFailed(generation, error) { __startupErrors.push(generation + ': ' + error); },
  setWorkCancelled(generation) { __startupErrors.push(generation + ': cancelled'); },
  setCurrentHeadingAnchor(index, anchor) { window.__currentHeading = {index, anchor}; },
  setTopLineNumber(line) { window.__topLine = line; },
  toggleTaskListItem(generation, line, checked) { __taskToggles.push({generation, line, checked}); }
};
for (const name of ['htmlUpdated', 'editLineNumberUpdated', 'anchorScrollRequested',
  'sourcePositionRequested', 'scrollRequested', 'crossCopyRequested', 'findTextRequested',
  'contentRequested', 'graphRenderDataReady', 'taskListToggleRejected', 'presentationModeRequested']) {
  __startupAdapter[name] = startupSignal(name);
}
window.vxWebJobs = {bind() { __jobsBound = true; }};
window.qt = {webChannelTransport: {}};
function QWebChannel(transport, callback) {
  const observeFirstPrerequisite = () => {
    window.__firstPrerequisite = {
      initialized: vxcore.initialized,
      mapper: !!vxcore.nodeLineMapper,
      headings: __headingReports.length,
      targets: __targetReports.length,
      ready: __nativeReadyCount,
      domReady: vxcore.domReady,
      adapter: !!window.vxMarkdownAdapter
    };
  };
  const deliver = () => callback({objects: {vxAdapter: __startupAdapter, vxJobs: {}}});
  if (__startupConfig.channelBeforeLoad) {
    deliver();
    observeFirstPrerequisite();
  } else {
    document.addEventListener('DOMContentLoaded', () => {
      observeFirstPrerequisite();
      setTimeout(deliver, 0);
    }, {once: true});
  }
}
)JS")
          .arg(QString::fromUtf8(QJsonDocument(config).toJson(QJsonDocument::Compact)));
  QString error;
  for (const auto *name :
       {"eventemitter.js", "vxcore.js", "vxworker.js", "utils.js", "markdownviewercore.js",
        "nodelinemapper.js", "crosscopy.js", "markjs.js", "imageviewer.js", "xss.min.js",
        "documentrenderer.js", "codeblockactions.js"}) {
    source += readFile(webDir() + QStringLiteral("/js/") + QLatin1String(name), &error) +
              QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  source += QStringLiteral(R"JS(
vxcore.on('initialized', () => __startupEvents.push('initialized'));
vxcore.on('ready', () => __startupEvents.push('ready'));
)JS");
  source += readFile(webDir() + QStringLiteral("/js/markdownviewer.js"), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  // A parser-blocking script runs before the real frame load event. Only the
  // native transport is a test collaborator; initialization/rendering helpers
  // and their native heading/copy publications are the production code.
  const auto frameHtml =
      QStringLiteral(
          "<!doctype html><html><body><div id='body-container'><div id='vx-content'></div></div>"
          "<div id='vx-inplace-preview'></div><script "
          "src='data:text/javascript;base64,%1'></script>"
          "</body></html>")
          .arg(QString::fromLatin1(source.toUtf8().toBase64()));
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  QSignalSpy loaded(&page, &QWebEnginePage::loadFinished);
  page.setHtml(QStringLiteral("<!doctype html><html><body><iframe width='640' height='480' "
                              "srcdoc=\"%1\"></iframe></body></html>")
                   .arg(frameHtml.toHtmlEscaped()));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 10000);
  QVERIFY(loaded.at(0).at(0).toBool());
  waitForDocument(page, QStringLiteral("startup"));

  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
const mapper = vxcore.nodeLineMapper;
const copier = vxcore.crossCopyer;
const searcher = vxcore.searcher;
vxcore.tryInitialize();
window.dispatchEvent(new Event('load'));
vxcore.tryInitialize();
const checkbox = vxcore.contentContainer.querySelector('.task-list-item-checkbox');
checkbox.click();
const heading = vxcore.contentContainer.querySelector('h1');
const folding = heading.querySelector('.vx-heading-fold-toggle');
folding.click();
const folded = vxcore.contentContainer.querySelector('.vx-heading-fold-content').hidden;
folding.click();
return {errors: __startupErrors, first: __firstPrerequisite, atReady: __atNativeReady,
  events: __startupEvents, nativeReady: __nativeReadyCount, targets: __targetReports,
  headings: __headingReports, completions: __completedGenerations, toggles: __taskToggles,
  helpersStable: mapper === vxcore.nodeLineMapper && copier === vxcore.crossCopyer && searcher === vxcore.searcher,
  bodyBound: vxcore.bodyContainer === document.getElementById('body-container'),
  previewBound: vxcore.inplacePreviewContainer === document.getElementById('vx-inplace-preview'),
  heading: heading.textContent, folded,
  expanded: !vxcore.contentContainer.querySelector('.vx-heading-fold-content').hidden,
  code: vxcore.contentContainer.querySelector('pre > code').textContent,
  toolbar: !!vxcore.contentContainer.querySelector('.vx-copy-btn')};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("errors")).toArray(), QJsonArray());
  const auto first = result.value(QStringLiteral("first")).toObject();
  QVERIFY(!first.value(QStringLiteral("initialized")).toBool());
  QVERIFY(!first.value(QStringLiteral("mapper")).toBool());
  QCOMPARE(first.value(QStringLiteral("headings")).toInt(), 0);
  QCOMPARE(first.value(QStringLiteral("targets")).toInt(), 0);
  QCOMPARE(first.value(QStringLiteral("ready")).toInt(), 0);
  QCOMPARE(first.value(QStringLiteral("domReady")).toBool(), !channelBeforeLoad);
  QCOMPARE(first.value(QStringLiteral("adapter")).toBool(), channelBeforeLoad);
  const auto atReady = result.value(QStringLiteral("atReady")).toObject();
  for (const auto *key : {"initialized", "helpers", "jobsBound", "signalsConnected"}) {
    QVERIFY2(atReady.value(QLatin1String(key)).toBool(), key);
  }
  QCOMPARE(atReady.value(QStringLiteral("headings")).toInt(), 1);
  QCOMPARE(atReady.value(QStringLiteral("targets")).toInt(), 1);
  QCOMPARE(result.value(QStringLiteral("events")).toArray(),
           QJsonArray::fromStringList({QStringLiteral("initialized"), QStringLiteral("ready")}));
  QCOMPARE(result.value(QStringLiteral("nativeReady")).toInt(), 1);
  QCOMPARE(result.value(QStringLiteral("completions")).toArray(),
           QJsonArray{QStringLiteral("startup")});
  const auto targets = result.value(QStringLiteral("targets")).toArray();
  QCOMPARE(targets.size(), 1);
  QCOMPARE(targets[0].toArray(),
           QJsonArray::fromStringList({QStringLiteral("No Background"), QStringLiteral("Evernote"),
                                       QStringLiteral("OneNote"), QStringLiteral("Microsoft Word"),
                                       QStringLiteral("WeChat Public Account Editor"),
                                       QStringLiteral("Raw HTML")}));
  const auto headings = result.value(QStringLiteral("headings")).toArray();
  QCOMPARE(headings.size(), 2);
  QCOMPARE(headings[0].toObject().value(QStringLiteral("headings")).toArray(), QJsonArray());
  const auto documentHeadings = headings[1].toObject().value(QStringLiteral("headings")).toArray();
  QCOMPARE(documentHeadings.size(), 1);
  QCOMPARE(documentHeadings[0].toObject().value(QStringLiteral("name")).toString(),
           QStringLiteral("Startup heading"));
  const auto toggles = result.value(QStringLiteral("toggles")).toArray();
  QCOMPARE(toggles.size(), 1);
  QCOMPARE(toggles[0].toObject().value(QStringLiteral("generation")).toString(),
           QStringLiteral("startup"));
  QCOMPARE(toggles[0].toObject().value(QStringLiteral("line")).toInt(), 2);
  QVERIFY(toggles[0].toObject().value(QStringLiteral("checked")).toBool());
  for (const auto *key :
       {"helpersStable", "bodyBound", "previewBound", "folded", "expanded", "toolbar"}) {
    QVERIFY2(result.value(QLatin1String(key)).toBool(), key);
  }
  QCOMPARE(result.value(QStringLiteral("heading")).toString(), QStringLiteral("Startup heading"));
  QCOMPARE(result.value(QStringLiteral("code")).toString(),
           QStringLiteral("one\ntwo\nthree\nfour\n"));
}

void TestMarkdownViewerJs::testStartup_initializesOnDomContentLoadedBeforeWindowLoad() {
  QString error;
  QString source = QStringLiteral(R"JS(
window.__events = [];
window.__readyBeforeLoad = false;
window.__windowLoadFired = false;
window.addEventListener('load', () => {
  window.__windowLoadFired = true;
  window.__events.push('window.load');
});
)JS");
  for (const auto *name : {"eventemitter.js", "vxcore.js"}) {
    source += readFile(webDir() + QStringLiteral("/js/") + QLatin1String(name), &error) +
              QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  source += QStringLiteral(R"JS(
window.__core = new VXCore();
window.__core.on('ready', () => {
  window.__readyBeforeLoad = !window.__windowLoadFired;
  window.__events.push('vxcore.ready');
});
document.addEventListener('DOMContentLoaded', () => {
  window.__readyStateAtDcl = document.readyState;
  window.__coreInteractive = new VXCore();
  window.__interactiveDomReady = window.__coreInteractive.domReady;
});
)JS");
  const auto frameHtml =
      QStringLiteral("<!doctype html><html><head><script "
                     "src='data:text/javascript;base64,%1'></script></head><body></body></html>")
          .arg(QString::fromLatin1(source.toUtf8().toBase64()));
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  QSignalSpy loaded(&page, &QWebEnginePage::loadFinished);
  page.setHtml(QStringLiteral("<!doctype html><html><body><iframe width='320' height='240' "
                              "srcdoc=\"%1\"></iframe></body></html>")
                   .arg(frameHtml.toHtmlEscaped()));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 10000);
  QVERIFY(loaded.at(0).at(0).toBool());

  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
return {
  initialized: window.__core.initialized,
  domReady: window.__core.domReady,
  readyBeforeLoad: window.__readyBeforeLoad,
  windowLoadFired: window.__windowLoadFired,
  readyStateAtDcl: window.__readyStateAtDcl,
  interactiveDomReady: window.__interactiveDomReady,
  events: window.__events
};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("initialized")).toBool());
  QVERIFY(result.value(QStringLiteral("domReady")).toBool());
  QVERIFY(result.value(QStringLiteral("readyBeforeLoad")).toBool());
  QVERIFY(result.value(QStringLiteral("windowLoadFired")).toBool());
  QCOMPARE(result.value(QStringLiteral("readyStateAtDcl")).toString(),
           QStringLiteral("interactive"));
  QVERIFY(result.value(QStringLiteral("interactiveDomReady")).toBool());
  QCOMPARE(result.value(QStringLiteral("events")).toArray(),
           QJsonArray({QStringLiteral("vxcore.ready"), QStringLiteral("window.load")}));
}

void TestMarkdownViewerJs::testInstall_loadBeforeChannel() {
  // DOM load already arrived: the channel callback joins the barrier.
  QJSEngine engine;
  setup(engine, true);

  QCOMPARE(engine.evaluate(QStringLiteral("window.__listeners.length")).toInt(), 1);
  QCOMPARE(engine.evaluate(QStringLiteral("window.__listeners[0].type")).toString(),
           QStringLiteral("click"));
}

void TestMarkdownViewerJs::testInstall_channelBeforeLoad() {
  // The QWebChannel callback ran first; there was no container yet, so the
  // 'ready' handler must install.
  QJSEngine engine;
  setup(engine, false);

  QCOMPARE(engine.evaluate(QStringLiteral("window.__listeners.length")).toInt(), 0);

  auto res = engine.evaluate(QStringLiteral("window.__fireReady()"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));

  QCOMPARE(engine.evaluate(QStringLiteral("window.__listeners.length")).toInt(), 1);
}

void TestMarkdownViewerJs::testInstall_onlyOnce() {
  // Both orders happening (channel first, then 'load') must still install once.
  QJSEngine engine;
  setup(engine, true);

  auto res = engine.evaluate(QStringLiteral("window.__fireReady()"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));

  QCOMPARE(engine.evaluate(QStringLiteral("window.__listeners.length")).toInt(), 1);
}

void TestMarkdownViewerJs::testClick_forwardsLineAndState() {
  QJSEngine engine;
  setup(engine, true);

  auto res = engine.evaluate(QStringLiteral("window.__click(window.__makeEvent(7, true))"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));

  QCOMPARE(engine.evaluate(QStringLiteral("window.__toggleCalls.length")).toInt(), 1);
  QCOMPARE(engine.evaluate(QStringLiteral("window.__toggleCalls[0].generation")).toString(),
           QStringLiteral("document-1"));
  QCOMPARE(engine.evaluate(QStringLiteral("window.__toggleCalls[0].line")).toInt(), 7);
  QCOMPARE(engine.evaluate(QStringLiteral("window.__toggleCalls[0].checked")).toBool(), true);
}

void TestMarkdownViewerJs::testClick_noSourceLineReverts() {
  QJSEngine engine;
  setup(engine, true);

  auto res = engine.evaluate(
      QStringLiteral("window.__ev = window.__makeEvent(null, true); window.__click(window.__ev)"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));

  QCOMPARE(engine.evaluate(QStringLiteral("window.__toggleCalls.length")).toInt(), 0);
  QCOMPARE(engine.evaluate(QStringLiteral("window.__ev.target.checked")).toBool(), false);
}

void TestMarkdownViewerJs::testReject_revertsCheckbox() {
  QJSEngine engine;
  setup(engine, true);

  auto res = engine.evaluate(
      QStringLiteral("window.__adapter.taskListToggleRejected.emit('document-1', 3)"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));

  QCOMPARE(engine.evaluate(QStringLiteral("window.__reverted.length")).toInt(), 1);
  QCOMPARE(engine.evaluate(QStringLiteral("window.__reverted[0]")).toString(),
           QStringLiteral("[data-source-line=\"3\"] input.task-list-item-checkbox"));
  res = engine.evaluate(
      QStringLiteral("window.vxcore.documentGeneration = 'document-2'; "
                     "window.__adapter.taskListToggleRejected.emit('document-1', 3);"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  QCOMPARE(engine.evaluate(QStringLiteral("window.__reverted.length")).toInt(), 1);
}

void TestMarkdownViewerJs::setupNavigationChannel(QWebEnginePage &p_page) {
  QString error;
  QString script = QStringLiteral(R"JS(
function signal() {
  const callbacks = [];
  return {connect(callback) { callbacks.push(callback); }, emit(...args) { callbacks.forEach(callback => callback(...args)); }};
}
for (const name of ['htmlUpdated', 'editLineNumberUpdated', 'anchorScrollRequested',
  'sourcePositionRequested', 'scrollRequested', 'crossCopyRequested', 'findTextRequested', 'contentRequested',
  'graphRenderDataReady', 'taskListToggleRejected', 'presentationModeRequested',
  'commentRunsUpdated', 'commentHighlightsUpdated', 'commentSelectionRequested']) {
  vxMarkdownAdapter[name] = signal();
}
window.__taskToggles = [];
vxMarkdownAdapter.toggleTaskListItem = (generation, line, checked) => __taskToggles.push({generation, line, checked});
vxMarkdownAdapter.setReady = function() {};
window.vxWebJobs = {bind() {}, setReady() {}};
var qt = {webChannelTransport: {}};
function QWebChannel(transport, callback) { callback({objects: {vxAdapter: vxMarkdownAdapter}}); }
vxOptions.protectFromXss = true;
vxcore.getWorker('document').addLangsToSkipHighlight(['mermaid']);
)JS");
  script += readFile(webDir() + QStringLiteral("/js/markdownviewer.js"), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QJsonObject result;
  evaluateNavigation(p_page, script + QStringLiteral("\nreturn {};"), result);
}

void TestMarkdownViewerJs::setupCommentPage(QWebEnginePage &p_page, const QString &p_source) {
  setupNavigationPage(p_page);
  setupNavigationChannel(p_page);
  vnotex::MarkdownHtmlOptions options;
  options.commentMapping = true;
  const auto rendered = vnotex::MarkdownHtmlRenderer::render(p_source.toUtf8(), options);
  QVERIFY2(rendered.error.isEmpty(), qPrintable(rendered.error));
  const QJsonObject data{{QStringLiteral("html"), rendered.html},
                         {QStringLiteral("runs"), rendered.commentRuns},
                         {QStringLiteral("source"), p_source}};
  QString script;
  QString error;
  for (const auto *name :
       {"vxworker.js", "sectionnumber.js", "nodelinemapper.js", "mark.js/mark.min.js"}) {
    script += readFile(webDir() + QStringLiteral("/js/") + QLatin1String(name), &error) +
              QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  script += QStringLiteral(R"JS(
window.__document = %1;
window.__activated = [];
vxMarkdownAdapter.activateComment = (token, id) => __activated.push([token, id]);
vxMarkdownAdapter.reportCommentSelection = (token, request, start, end) => {
  window.__reply = [start, end];
};
window.__select = (node, start, other, end) => {
  const range = document.createRange();
  range.setStart(node, start);
  range.setEnd(other, end);
  getSelection().removeAllRanges();
  getSelection().addRange(range);
  window.__reply = null;
  vxMarkdownAdapter.commentSelectionRequested.emit('reader', 'request');
  return __reply;
};
vxMarkdownAdapter.setTopLineNumber = function() {};
vxMarkdownAdapter.setCurrentHeadingAnchor = function() {};
vxMarkdownAdapter.setHeadings = function() {};
vxcore.nodeLineMapper = new NodeLineMapper(vxcore, vxcore.contentContainer);
vxcore.setHeadingFoldingEnabled(true);
vxMarkdownAdapter.htmlUpdated.emit(__document.html, 'reader');
return {};
)JS")
                .arg(QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)));
  QJsonObject result;
  evaluateNavigation(p_page, script, result);
  waitForDocument(p_page, QStringLiteral("reader"));
  evaluateNavigation(p_page, QStringLiteral(R"JS(
vxMarkdownAdapter.commentRunsUpdated.emit('reader', __document.runs);
return {};
)JS"),
                     result);
}

void TestMarkdownViewerJs::testHashtags_readerStyleAndSelection() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  const auto tag = QStringLiteral("#一个中文标签");
  const auto source = tag + QStringLiteral(" 如何是这样的呢？ 真的吗？");
  setupCommentPage(page, source);
  QString error;
  const auto css = readFile(webDir() + QStringLiteral("/css/markdowndocument.css"), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QJsonObject result;
  evaluateNavigation(
      page,
      QStringLiteral(R"JS(
const style = document.createElement('style');
style.textContent = %1[0];
document.head.appendChild(style);
const paragraph = vxcore.contentContainer.querySelector('p');
const tag = paragraph.querySelector('.vx-hashtag');
const fill = () => getComputedStyle(tag).backgroundColor;
paragraph.style.color = 'black';
const light = fill();
paragraph.style.color = 'white';
return {text: paragraph.textContent, tag: tag.textContent,
        tinted: light !== fill() && fill() !== getComputedStyle(paragraph).backgroundColor,
        selection: __select(tag, 0, tag, tag.childNodes.length)};
)JS")
          .arg(QString::fromUtf8(QJsonDocument(QJsonArray{css}).toJson(QJsonDocument::Compact))),
      result);
  QCOMPARE(result.value(QStringLiteral("text")).toString(), source);
  QCOMPARE(result.value(QStringLiteral("tag")).toString(), tag);
  QVERIFY(result.value(QStringLiteral("tinted")).toBool());
  QCOMPARE(result.value(QStringLiteral("selection")).toArray(), QJsonArray({0, tag.size()}));
}

void TestMarkdownViewerJs::testComments_selectionProjection() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  const auto source = QStringLiteral("# Heading\n\n[echo](one) **echo** [echo](two) &amp; "
                                     "\U0001f600\nnext line\n\n| A | B |\n| --- | --- |\n"
                                     "| cell | cell |\n\n```text\nalpha\n\nbeta\n```\n");
  setupCommentPage(page, source);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
const [first, second] = document.querySelectorAll('p a');
const tail = second.nextSibling;
const amp = tail.data.indexOf('&');
const smile = tail.data.indexOf('\ud83d');
const code = document.querySelector('pre code').firstChild;
const cell = document.querySelectorAll('td')[1];
const reply = {
  duplicate: __select(second, 0, second, second.childNodes.length),
  formatted: __select(first.firstChild, 1, second.firstChild, 3),
  entity: __select(tail, amp, tail, amp + 1),
  unicode: __select(tail, smile, tail, smile + 2),
  split: __select(tail, smile + 1, tail, smile + 2),
  multiline: __select(second.firstChild, 0, tail, tail.data.indexOf('next') + 4),
  cell: __select(cell, 0, cell, 1),
  code: __select(code, 2, code, code.data.indexOf('beta') + 3),
  collapsed: __select(code, 2, code, 2)
};
vxcore.getWorker('sectionnumber').setPushedOptions({enabled:true, pattern:'1.1.'});
const number = document.querySelector('.vx-section-number');
reply.generated = __select(number, 0, number, 1);
reply.mixed = __select(number.firstChild, 0, number.nextSibling, 2);
second.after(second.cloneNode(true));
reply.ambiguous = __select(second.firstChild, 0, second.firstChild, 4);
return reply;
)JS"),
                     result);
  const auto third = source.lastIndexOf(QStringLiteral("echo"));
  const auto amp = source.indexOf(QStringLiteral("&amp;"));
  const auto cell = source.lastIndexOf(QStringLiteral("cell"));
  QCOMPARE(result.value(QStringLiteral("duplicate")).toArray(), QJsonArray({third, third + 4}));
  QCOMPARE(result.value(QStringLiteral("formatted")).toArray(),
           QJsonArray({source.indexOf(QStringLiteral("echo")) + 1, third + 3}));
  QCOMPARE(result.value(QStringLiteral("entity")).toArray(), QJsonArray({amp, amp + 5}));
  QCOMPARE(result.value(QStringLiteral("unicode")).toArray(), QJsonArray({amp + 6, amp + 8}));
  QCOMPARE(result.value(QStringLiteral("multiline")).toArray(),
           QJsonArray({third, source.indexOf(QStringLiteral("next")) + 4}));
  QCOMPARE(result.value(QStringLiteral("cell")).toArray(), QJsonArray({cell, cell + 4}));
  QCOMPARE(result.value(QStringLiteral("code")).toArray(),
           QJsonArray({source.indexOf(QStringLiteral("alpha")) + 2,
                       source.indexOf(QStringLiteral("beta")) + 3}));
  for (const auto *key : {"collapsed", "split", "generated", "mixed", "ambiguous"}) {
    QCOMPARE(result.value(QLatin1String(key)).toArray(), QJsonArray({-1, -1}));
  }
}

void TestMarkdownViewerJs::testComments_liveHighlightsAndExport() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  const auto source = QStringLiteral("# Title\n\n[echo](first) **bold** [echo](second) &amp; more");
  setupCommentPage(page, source);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
const root = vxcore.contentContainer;
const first = __document.source.indexOf('echo');
const second = __document.source.lastIndexOf('echo');
const end = __document.source.indexOf('&amp;') + 5;
const comments = [
  {id:'focus', start:second, end:second + 4, color:'rgba(0,120,80,0.6)', selected:true},
  {id:'wide', start:first + 1, end, color:'rgba(255,120,0,0.4)', selected:false}
];
root.querySelector('p').style.marginTop = '900px';
vxMarkdownAdapter.setSavedContent = (...args) => { window.__saved = JSON.stringify(args); };
vxcore.saveContent('reader');
const clean = __saved;
root.querySelector('.vx-heading-fold-toggle').click();
vxMarkdownAdapter.commentHighlightsUpdated.emit('reader', comments, 'focus');
vxMarkdownAdapter.commentHighlightsUpdated.emit('obsolete', [], '');
const target = root.querySelectorAll('p a')[1];
const rect = target.getBoundingClientRect();
const visible = rect.height > 0 && rect.top >= 0 && rect.bottom <= innerHeight;
target.dispatchEvent(new MouseEvent('click', {bubbles:true, cancelable:true,
  clientX:rect.left + rect.width / 2, clientY:rect.top + rect.height / 2}));
window.__painted = () => Array.from(CSS.highlights.values(), group =>
  Array.from(group, range => range.toString()).join('')).sort();
vxcore.saveContent('reader');
const exported = clean === __saved;
const painted = __painted();
new Mark(root).mark('ch', {element:'span', className:'vx-search-match'});
vxcore.getWorker('sectionnumber').setPushedOptions({enabled:true, pattern:'1.1.'});
return {visible, activated:__activated, painted, exported};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("visible")).toBool());
  const QJsonArray activation{QStringLiteral("reader"), QStringLiteral("focus")};
  QCOMPARE(result.value(QStringLiteral("activated")).toArray(), QJsonArray{QJsonValue(activation)});
  QVERIFY(result.value(QStringLiteral("exported")).toBool());
  const auto painted = QJsonArray::fromStringList({"cho bold echo &", "echo"});
  QCOMPARE(result.value(QStringLiteral("painted")).toArray(), painted);
  evaluateNavigation(page, QStringLiteral(R"JS(
const match = document.querySelectorAll('p a .vx-search-match')[1].firstChild;
const painted = __painted();
const selection = __select(match, 0, match, 2);
vxMarkdownAdapter.htmlUpdated.emit(__document.html, 'replacement');
vxMarkdownAdapter.commentRunsUpdated.emit('reader', __document.runs);
vxMarkdownAdapter.commentHighlightsUpdated.emit('reader', [{id:'old',start:0,end:20}], '');
return {painted, selection, replaced:__painted()};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("painted")).toArray(), painted);
  const auto second = source.lastIndexOf(QStringLiteral("echo"));
  QCOMPARE(result.value(QStringLiteral("selection")).toArray(),
           QJsonArray({second + 1, second + 3}));
  QVERIFY(result.value(QStringLiteral("replaced")).toArray().isEmpty());
  waitForDocument(page, QStringLiteral("replacement"));
}

void TestMarkdownViewerJs::testTaskList_nativeSourceMapping() {
  for (bool protectedView : {false, true}) {
    QWebEngineProfile profile;
    QWebEnginePage page(&profile);
    setupNavigationPage(page, protectedView);
    setupNavigationChannel(page);
    QJsonObject result;
    renderNavigationDocument(
        page,
        QStringLiteral("- [ ] Parent\n  - [X] Nested\n- [x] Done\n\n```mermaid\nflowchart "
                       "LR\n```\n\n```cpp\nint x;\n```"),
        QStringLiteral("tasks-1"));
    evaluateNavigation(page, QStringLiteral(R"JS(
const boxes = Array.from(vxcore.contentContainer.querySelectorAll('input.task-list-item-checkbox'));
const initial = boxes.map(box => box.checked);
const lines = boxes.map(box => Number(box.closest('[data-source-line]').dataset.sourceLine));
boxes.forEach(box => box.click());
const documentWorker = vxcore.getWorker('document');
return {initial, lines, toggles: __taskToggles, enabled: boxes.every(box => !box.disabled),
  diagrams: documentWorker.getCodeNodes(['mermaid']).map(node => node.textContent.trim()),
  ordinaryCode: documentWorker.getCodeNodes().map(node => node.textContent.trim()),
  codeLines: Array.from(vxcore.contentContainer.querySelectorAll('pre > code'), node =>
    Number(node.closest('[data-source-line]').dataset.sourceLine))};
)JS"),
                       result);
    QCOMPARE(result.value(QStringLiteral("initial")).toArray(), QJsonArray({false, true, true}));
    QCOMPARE(result.value(QStringLiteral("lines")).toArray(), QJsonArray({0, 1, 2}));
    QVERIFY(result.value(QStringLiteral("enabled")).toBool());
    const auto toggles = result.value(QStringLiteral("toggles")).toArray();
    QCOMPARE(toggles.size(), 3);
    for (int index = 0; index < toggles.size(); ++index) {
      const auto toggle = toggles[index].toObject();
      QCOMPARE(toggle.value(QStringLiteral("generation")).toString(), QStringLiteral("tasks-1"));
      QCOMPARE(toggle.value(QStringLiteral("line")).toInt(), index);
      QCOMPARE(toggle.value(QStringLiteral("checked")).toBool(), index == 0);
    }
    QCOMPARE(result.value(QStringLiteral("diagrams")).toArray(),
             QJsonArray::fromStringList({"flowchart LR"}));
    QCOMPARE(result.value(QStringLiteral("ordinaryCode")).toArray(),
             QJsonArray::fromStringList({"int x;"}));
    QCOMPARE(result.value(QStringLiteral("codeLines")).toArray(), QJsonArray({4, 8}));
    renderNavigationDocument(page, QStringLiteral("- [ ] Replacement"), QStringLiteral("tasks-2"));
    evaluateNavigation(page, QStringLiteral(R"JS(
const box = vxcore.contentContainer.querySelector('input');
box.click();
vxMarkdownAdapter.taskListToggleRejected.emit('tasks-1', 0);
const staleUnchanged = box.checked;
vxMarkdownAdapter.taskListToggleRejected.emit('tasks-2', 0);
return {staleUnchanged, currentReverted: !box.checked, toggle: __taskToggles[3],
  diagrams: vxcore.getWorker('document').getCodeNodes(['mermaid']).length};
)JS"),
                       result);
    QVERIFY(result.value(QStringLiteral("staleUnchanged")).toBool());
    QVERIFY(result.value(QStringLiteral("currentReverted")).toBool());
    QCOMPARE(result.value(QStringLiteral("toggle"))
                 .toObject()
                 .value(QStringLiteral("generation"))
                 .toString(),
             QStringLiteral("tasks-2"));
    QCOMPARE(result.value(QStringLiteral("diagrams")).toInt(), 0);
  }
}

void TestMarkdownViewerJs::testDocument_latestPendingAndCompletion() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page, true);
  renderNavigationDocument(page,
                           QStringLiteral("[Held](held.md) ![Image](data:image/png;base64,AAAA)"),
                           QStringLiteral("held"), false);
  renderNavigationDocument(page, QStringLiteral("[Discarded](discarded.md)"),
                           QStringLiteral("discarded"), false);
  renderNavigationDocument(page, QString(), QStringLiteral("empty"), false);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
window.__oldImageCallback = __finishImage;
const result = {completed: __completedGenerations.slice(), targets: vxcore.getNavigationTargets().targets};
__oldImageCallback('');
return result;
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("completed")).toArray(), QJsonArray());
  QCOMPARE(result.value(QStringLiteral("targets")).toArray(), QJsonArray());
  waitForDocument(page, QStringLiteral("empty"));
  evaluateNavigation(page, QStringLiteral(R"JS(
return {empty: vxcore.contentContainer.childNodes.length === 0, completed: __completedGenerations};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("empty")).toBool());
  QCOMPARE(result.value(QStringLiteral("completed")).toArray(),
           QJsonArray::fromStringList({"held", "empty"}));
  renderNavigationDocument(page, QStringLiteral("[Current](current.md)"),
                           QStringLiteral("current"));
  evaluateNavigation(page, QStringLiteral(R"JS(
__oldImageCallback('data:image/png;base64,AAAA');
vxcore.finishWorker('document', 'held');
vxcore.finishWorker('document', 'current');
const snapshot = vxcore.getNavigationTargets();
return {completed: __completedGenerations, images: vxcore.contentContainer.querySelectorAll('img').length,
  destinations: snapshot.targets.map(target => vxcore.resolveNavigationTarget(snapshot.snapshot, target.index).href)};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("completed")).toArray(),
           QJsonArray::fromStringList({"held", "empty", "current"}));
  QCOMPARE(result.value(QStringLiteral("images")).toInt(), 0);
  QCOMPARE(result.value(QStringLiteral("destinations")).toArray(),
           QJsonArray::fromStringList({"current.md"}));
}

void TestMarkdownViewerJs::setupCodePage(QWebEnginePage &p_page, bool p_highlighter,
                                         bool p_actionsFirst) {
  setupNavigationPage(p_page);
  QString error;
  QString source = QStringLiteral(R"JS(
window.vxI18n = {tr: key => key};
window.__codeRequests = [];
window.__codeEvents = [];
window.__failedGenerations = [];
window.__cancelledGenerations = [];
window.vxMarkdownAdapter.setWorkFailed = (generation, error) =>
  __failedGenerations.push({generation, error});
window.vxMarkdownAdapter.setWorkCancelled = generation => __cancelledGenerations.push(generation);
window.vxCodeHighlightBridge = {
  highlightCodeBlocks: (id, generation, blocks) => __codeRequests.push({id, generation, blocks})
};
vxcore.on('codeTokensInstalled', generation => __codeEvents.push(['success', generation]));
vxcore.on('codeHighlightTerminated', (generation, status) => __codeEvents.push([status, generation]));
)JS");
  QStringList scripts{QStringLiteral("vxworker.js")};
  if (p_actionsFirst) {
    scripts.append(QStringLiteral("codeblockactions.js"));
  }
  if (p_highlighter) {
    scripts.append(QStringLiteral("codeblockhighlighter.js"));
  }
  if (!p_actionsFirst) {
    scripts.append(QStringLiteral("codeblockactions.js"));
  }
  for (const auto &name : scripts) {
    source += readFile(webDir() + QStringLiteral("/js/") + name, &error) + QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  const auto dreamy = readFile(webDir() + QStringLiteral("/../themes/dreamy/web.css"), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  const auto actions = readFile(webDir() + QStringLiteral("/css/codeblockactions.css"), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  const QJsonObject assets{{QStringLiteral("source"), source},
                           {QStringLiteral("css"), dreamy + actions}};
  QJsonObject result;
  evaluateNavigation(
      p_page,
      QStringLiteral(R"JS(
const assets = %1;
const style = document.createElement('style');
style.textContent = assets.css + '\nbody { --vx-code-block-bg: initial; }\npre code {font-family:monospace;font-size:16px}';
document.head.appendChild(style);
const script = document.createElement('script');
script.textContent = assets.source;
document.head.appendChild(script);
return {ready: !!vxcore.getWorker('codeblockactions')};
)JS")
          .arg(QString::fromUtf8(QJsonDocument(assets).toJson(QJsonDocument::Compact))),
      result);
  QVERIFY(result.value(QStringLiteral("ready")).toBool());
}

void TestMarkdownViewerJs::takeCodeRequest(QWebEnginePage &p_page, QJsonObject &p_request) {
  QJsonObject result;
  const auto available = [&]() {
    evaluateNavigation(p_page, QStringLiteral("return {request: __codeRequests.shift() || null};"),
                       result);
    return result.value(QStringLiteral("request")).isObject();
  };
  QVERIFY(QTest::qWaitFor(available, 5000));
  p_request = result.value(QStringLiteral("request")).toObject();
}

QJsonObject TestMarkdownViewerJs::highlightCodeRequest(const QJsonObject &p_request) {
  const auto theme = vte::SyntaxHighlighting::resolveTheme(QString());
  vte::SyntaxHighlighting highlighter(theme);
  QJsonArray blocks;
  QString css = theme.css;
  for (const auto &value : p_request.value(QStringLiteral("blocks")).toArray()) {
    const auto block = value.toObject();
    const auto text = block.value(QStringLiteral("text")).toString();
    const auto highlighted = highlighter.highlight(
        QStringView(text), block.value(QStringLiteral("language")).toString());
    if (!highlighted.error.isEmpty() || highlighted.cancelled) {
      return {{QStringLiteral("status"), QStringLiteral("error")},
              {QStringLiteral("error"), highlighted.error}};
    }
    QJsonArray tokens;
    QJsonArray styles;
    for (const auto &token : highlighted.tokens) {
      tokens.append(QJsonArray{static_cast<qint64>(token.offset), static_cast<qint64>(token.length),
                               token.styleIndex});
    }
    for (const auto &style : highlighted.styles) {
      styles.append(style.className);
    }
    css += highlighted.css;
    blocks.append(QJsonObject{{QStringLiteral("id"), block.value(QStringLiteral("id"))},
                              {QStringLiteral("tokens"), tokens},
                              {QStringLiteral("styles"), styles}});
  }
  return {{QStringLiteral("status"), QStringLiteral("success")},
          {QStringLiteral("themeClass"), theme.className},
          {QStringLiteral("css"), css},
          {QStringLiteral("blocks"), blocks}};
}

void TestMarkdownViewerJs::deliverCodeResult(QWebEnginePage &p_page, const QJsonObject &p_request,
                                             const QJsonObject &p_result) {
  const QJsonObject payload{{QStringLiteral("request"), p_request},
                            {QStringLiteral("result"), p_result}};
  QJsonObject result;
  evaluateNavigation(
      p_page,
      QStringLiteral(R"JS(
const payload = %1;
vxcore.getWorker('codehighlight').handleNativeResult(payload.request.id,
  payload.request.generation, payload.result);
return {delivered: true};
)JS")
          .arg(QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact))),
      result);
  QVERIFY(result.value(QStringLiteral("delivered")).toBool());
}

void TestMarkdownViewerJs::testCodeActions_layoutCopyAndOffline() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupCodePage(page, false);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
vxOptions.codeBlockLineNumberEnabled = true;
vxOptions.codeBlockLineWrapEnabled = true;
vxcore.contentContainer.style.width = '260px';
window.__source = '0123456789 '.repeat(24) + '\n\t<raw> & \uD834\uDD1E\n\n' +
  Array.from({length: 998}, (_, index) => 'line ' + (index + 4)).join('\n');
window.__copies = [];
document.execCommand = command => {
  if (command === 'copy') {
    const event = new ClipboardEvent('copy', {clipboardData: new DataTransfer(), cancelable: true});
    document.dispatchEvent(event);
    __copies.push(event.clipboardData.getData('text/plain'));
  }
  return true;
};
vxcore.setRenderedHtml('<pre><code>' + __source.replace(/&/g, '&amp;').replace(/</g, '&lt;') +
  '</code></pre><pre class="language-txt"><code></code></pre>', 'layout');
window.__alignment = () => {
  const pre = vxcore.contentContainer.querySelector('pre');
  const code = pre.querySelector('code');
  const gutter = pre.querySelector('.vx-code-gutter');
  const rows = gutter.children;
  const range = document.createRange();
  const offsets = [0, __source.indexOf('\n') + 1];
  const aligned = offsets.every((offset, index) => {
    range.setStart(code.firstChild, offset);
    range.setEnd(code.firstChild, offset + 1);
    const text = range.getBoundingClientRect();
    const row = rows[index].getBoundingClientRect();
    return Math.abs(text.top + text.height / 2 - row.top - row.height / 2) < 2;
  });
  return {aligned, count: rows.length, gap: rows[1].getBoundingClientRect().top -
    rows[0].getBoundingClientRect().top, width: gutter.getBoundingClientRect().width,
    digits: getComputedStyle(rows[1000], '::before').content,
    emptyCount: vxcore.contentContainer.querySelectorAll('pre')[1]
      .querySelector('.vx-code-gutter').children.length};
};
return {submitted: true};
)JS"),
                     result);
  waitForDocument(page, QStringLiteral("layout"));
  evaluateNavigation(page, QStringLiteral("return __alignment();"), result);
  QVERIFY(result.value(QStringLiteral("aligned")).toBool());
  QCOMPARE(result.value(QStringLiteral("count")).toInt(), 1001);
  QCOMPARE(result.value(QStringLiteral("emptyCount")).toInt(), 1);
  QCOMPARE(result.value(QStringLiteral("digits")).toString(), QStringLiteral("\"1001\""));
  const auto originalGap = result.value(QStringLiteral("gap")).toDouble();
  const auto originalWidth = result.value(QStringLiteral("width")).toDouble();
  QVERIFY(originalGap > 24);

  evaluateNavigation(page, QStringLiteral(R"JS(
const pre = vxcore.contentContainer.querySelector('pre');
const wrapper = pre.closest('.code-toolbar');
wrapper.querySelector('.vx-copy-btn').click();
vxcore.emit('codeTokensInstalled', 'layout');
wrapper.querySelector('.vx-copy-btn').click();
const rect = pre.getBoundingClientRect();
const worker = vxcore.getWorker('codeblockactions');
const action = worker.resolveContextAction(rect.left + rect.width / 2, rect.top + 10);
worker.activateContextAction(action.id);
const collapsed = wrapper.classList.contains('vx-collapsed');
worker.activateContextAction(action.id);
const once = wrapper.classList.contains('vx-collapsed');
wrapper.querySelector('.vx-collapse-btn').click();
return {exact: __copies.length === 2 && __copies.every(text => text === __source),
  noGutterText: pre.textContent === __source,
  inaccessible: pre.querySelector('.vx-code-gutter').getAttribute('aria-hidden') === 'true',
  collapsed, once, expanded: !wrapper.classList.contains('vx-collapsed'),
  taggedPrePadding: getComputedStyle(vxcore.contentContainer.querySelectorAll('pre')[1]).paddingTop,
  untaggedPrePadding: getComputedStyle(pre).paddingTop,
  preMargin: getComputedStyle(pre).marginTop,
  taggedCodePadding: getComputedStyle(vxcore.contentContainer.querySelectorAll('code')[1]).paddingTop,
  untaggedCodePadding: getComputedStyle(pre.querySelector('code')).paddingTop,
  numberedCodePaddingLeft: getComputedStyle(pre.querySelector('code')).paddingLeft};
)JS"),
                     result);
  for (const auto *key :
       {"exact", "noGutterText", "inaccessible", "collapsed", "once", "expanded"}) {
    QVERIFY2(result.value(QLatin1String(key)).toBool(), key);
  }
  QCOMPARE(result.value(QStringLiteral("taggedPrePadding")).toString(), QStringLiteral("16px"));
  QCOMPARE(result.value(QStringLiteral("untaggedPrePadding")).toString(), QStringLiteral("16px"));
  QCOMPARE(result.value(QStringLiteral("preMargin")).toString(), QStringLiteral("8px"));
  QCOMPARE(result.value(QStringLiteral("taggedCodePadding")).toString(), QStringLiteral("0px"));
  QCOMPARE(result.value(QStringLiteral("untaggedCodePadding")).toString(), QStringLiteral("0px"));
  QCOMPARE(result.value(QStringLiteral("numberedCodePaddingLeft")).toString(),
           QStringLiteral("8px"));

  evaluateNavigation(page, QStringLiteral(R"JS(
vxcore.contentContainer.style.width = '520px';
return {resized: true};
)JS"),
                     result);
  const auto resized = [&]() {
    evaluateNavigation(page, QStringLiteral("return __alignment();"), result);
    return result.value(QStringLiteral("aligned")).toBool() &&
           result.value(QStringLiteral("gap")).toDouble() < originalGap;
  };
  QVERIFY(QTest::qWaitFor(resized, 5000));
  evaluateNavigation(page, QStringLiteral(R"JS(
vxcore.contentContainer.querySelector('code').style.fontSize = '22px';
vxcore.contentContainer.style.zoom = '1.25';
return {zoomed: true};
)JS"),
                     result);
  const auto zoomed = [&]() {
    evaluateNavigation(page, QStringLiteral("return __alignment();"), result);
    return result.value(QStringLiteral("aligned")).toBool() &&
           result.value(QStringLiteral("width")).toDouble() > originalWidth * 1.5;
  };
  QVERIFY(QTest::qWaitFor(zoomed, 5000));

  QString error;
  const auto actions = readFile(webDir() + QStringLiteral("/js/codeblockactions.js"), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  const QJsonObject assets{{QStringLiteral("source"), actions}};
  evaluateNavigation(
      page,
      QStringLiteral(R"JS(
const assets = %1;
const frame = document.createElement('iframe');
document.body.appendChild(frame);
const offline = frame.contentWindow;
const doc = offline.document;
doc.body.innerHTML = vxcore.contentContainer.outerHTML;
for (const original of document.head.querySelectorAll('style')) {
  const style = doc.createElement('style');
  style.textContent = original.textContent;
  doc.head.appendChild(style);
}
offline.vxI18n = {tr: key => key};
window.__offline = offline;
offline.__copied = null;
offline.__originalCopy = doc.querySelector('.vx-copy-btn');
doc.execCommand = () => {
  const event = new offline.ClipboardEvent('copy',
    {clipboardData: new offline.DataTransfer(), cancelable: true});
  doc.dispatchEvent(event);
  offline.__copied = event.clipboardData.getData('text/plain');
  return true;
};
const script = doc.createElement('script');
script.textContent = assets.source;
doc.head.appendChild(script);
return {installed: true};
)JS")
          .arg(QString::fromUtf8(QJsonDocument(assets).toJson(QJsonDocument::Compact))),
      result);
  const auto rebound = [&]() {
    evaluateNavigation(page, QStringLiteral(R"JS(
return {ready: __offline.document.querySelector('.vx-copy-btn') !== __offline.__originalCopy};
)JS"),
                       result);
    return result.value(QStringLiteral("ready")).toBool();
  };
  QVERIFY(QTest::qWaitFor(rebound, 5000));
  evaluateNavigation(page, QStringLiteral(R"JS(
const offline = __offline;
const wrapper = offline.document.querySelector('.code-toolbar');
wrapper.querySelector('.vx-copy-btn').click();
wrapper.querySelector('.vx-collapse-btn').click();
return {offline: !offline.vxcore, exact: offline.__copied === __source,
  collapsed: wrapper.classList.contains('vx-collapsed'),
  rows: wrapper.querySelectorAll('.vx-code-gutter > span').length,
  oneToolbar: wrapper.querySelectorAll('.toolbar').length === 1};
)JS"),
                     result);
  for (const auto *key : {"offline", "exact", "collapsed", "oneToolbar"}) {
    QVERIFY2(result.value(QLatin1String(key)).toBool(), key);
  }
  QCOMPARE(result.value(QStringLiteral("rows")).toInt(), 1001);

  // Toolbar opt-out must not suppress independent wrapping/numbering work.
  evaluateNavigation(page, QStringLiteral(R"JS(
vxOptions.removeCodeToolBarEnabled = true;
vxcore.setRenderedHtml('<pre><code>one\ntwo\nthree\nfour</code></pre>', 'no-toolbar');
return {submitted: true};
)JS"),
                     result);
  waitForDocument(page, QStringLiteral("no-toolbar"));
  evaluateNavigation(page, QStringLiteral(R"JS(
return {buttons: vxcore.contentContainer.querySelectorAll('button').length,
  rows: vxcore.contentContainer.querySelectorAll('.vx-code-gutter > span').length,
  wrapping: getComputedStyle(vxcore.contentContainer.querySelector('code')).whiteSpace};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("buttons")).toInt(), 0);
  QCOMPARE(result.value(QStringLiteral("rows")).toInt(), 4);
  QCOMPARE(result.value(QStringLiteral("wrapping")).toString(), QStringLiteral("pre-wrap"));
}

void TestMarkdownViewerJs::testCodeHighlight_batchesPreserveText() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupCodePage(page);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
vxcore.getWorker('document').addLangsToSkipHighlight(['mermaid']);
window.__sources = ['const value = "<img src=x onerror=alert(1)> & \uD834\uDD1E";\r\n\t// end\n',
  'a\n\n', '', 'no final newline', 'x'.repeat(270000)];
while (__sources.length < 70) { __sources.push('const n = 1;\n'); }
const escape = text => text.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/\r/g, '&#13;');
vxcore.setRenderedHtml(__sources.map((text, index) =>
  '<pre class="language-javascript"><code class="' +
  (index === 4 ? 'language-unknown-vnote' : '') + '">' + escape(text) + '</code></pre>').join('') +
  '<pre><code class="language-mermaid">graph TD; A--&gt;B</code></pre>', 'tokens');
return {submitted: true};
)JS"),
                     result);
  QJsonObject request;
  int blocks = 0;
  int batches = 0;
  while (blocks < 70) {
    takeCodeRequest(page, request);
    const auto batch = request.value(QStringLiteral("blocks")).toArray();
    QVERIFY(!batch.isEmpty());
    QVERIFY(batch.size() <= 64);
    qsizetype size = 0;
    for (const auto &block : batch) {
      size += block.toObject().value(QStringLiteral("text")).toString().size();
    }
    QVERIFY(batch.size() == 1 || size <= 256 * 1024);
    const auto highlighted = highlightCodeRequest(request);
    QCOMPARE(highlighted.value(QStringLiteral("status")).toString(), QStringLiteral("success"));
    deliverCodeResult(page, request, highlighted);
    blocks += batch.size();
    ++batches;
  }
  QVERIFY(batches >= 3);
  waitForDocument(page, QStringLiteral("tokens"));
  evaluateNavigation(page, QStringLiteral(R"JS(
const codes = Array.from(vxcore.contentContainer.querySelectorAll('pre > code'));
const code = codes[0];
const pre = code.parentElement;
let copied = null;
document.execCommand = () => {
  const event = new ClipboardEvent('copy', {clipboardData: new DataTransfer(), cancelable: true});
  document.dispatchEvent(event);
  copied = event.clipboardData.getData('text/plain');
  return true;
};
code.closest('.code-toolbar').querySelector('.vx-copy-btn').click();
return {exact: __sources.every((source, index) => codes[index].textContent === source),
  exactCopy: copied === __sources[0],
  safe: code.querySelector('img') === null, tokens: code.querySelectorAll('span').length,
  cssInHead: document.head.querySelectorAll('style#vx-syntax-style').length === 1,
  theme: pre.classList.contains('vx-codeblock') && pre.classList.length > 2,
  baseColor: getComputedStyle(pre).color === getComputedStyle(code).color,
  baseBackground: getComputedStyle(pre).backgroundColor === getComputedStyle(code).backgroundColor,
  padding: getComputedStyle(code).paddingTop, prePadding: getComputedStyle(pre).paddingTop,
  preMargin: getComputedStyle(pre).marginTop,
  diagrams: codes[70].textContent === 'graph TD; A-->B' &&
    !codes[70].parentElement.classList.contains('vx-codeblock'),
  toolbars: vxcore.contentContainer.querySelectorAll('.toolbar').length,
  events: __codeEvents, failed: __failedGenerations};
)JS"),
                     result);
  for (const auto *key : {"exact", "exactCopy", "safe", "cssInHead", "theme", "baseColor",
                          "baseBackground", "diagrams"}) {
    QVERIFY2(result.value(QLatin1String(key)).toBool(), key);
  }
  QVERIFY(result.value(QStringLiteral("tokens")).toInt() > 0);
  QCOMPARE(result.value(QStringLiteral("padding")).toString(), QStringLiteral("0px"));
  QCOMPARE(result.value(QStringLiteral("prePadding")).toString(), QStringLiteral("16px"));
  QCOMPARE(result.value(QStringLiteral("preMargin")).toString(), QStringLiteral("8px"));
  QCOMPARE(result.value(QStringLiteral("toolbars")).toInt(), 70);
  QCOMPARE(result.value(QStringLiteral("failed")).toArray(), QJsonArray());
  QCOMPARE(
      result.value(QStringLiteral("events")).toArray(),
      (QJsonArray{QJsonValue(QJsonArray{QStringLiteral("success"), QStringLiteral("tokens")})}));
}

void TestMarkdownViewerJs::testCodeHighlight_zeroAndDisabled_data() {
  QTest::addColumn<bool>("highlighter");
  QTest::addColumn<bool>("actionsFirst");
  QTest::newRow("highlighter-first") << true << false;
  QTest::newRow("actions-first") << true << true;
  QTest::newRow("absent-or-disabled-highlighter") << false << false;
}

void TestMarkdownViewerJs::testCodeHighlight_zeroAndDisabled() {
  QFETCH(bool, highlighter);
  QFETCH(bool, actionsFirst);
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupCodePage(page, highlighter, actionsFirst);
  renderNavigationDocument(page, QString(), QStringLiteral("zero"));
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
return {requests: __codeRequests.length, events: __codeEvents, debt: vxcore.numOfOngoingWorkers};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("requests")).toInt(), 0);
  QCOMPARE(result.value(QStringLiteral("debt")).toInt(), 0);
  QCOMPARE(result.value(QStringLiteral("events")).toArray().size(), highlighter ? 1 : 0);
  renderNavigationDocument(page, QStringLiteral("```unknown\none\ntwo\nthree\nfour\n```"),
                           QStringLiteral("plain"), false);
  if (highlighter) {
    QJsonObject request;
    takeCodeRequest(page, request);
    deliverCodeResult(page, request, highlightCodeRequest(request));
  }
  waitForDocument(page, QStringLiteral("plain"));
  evaluateNavigation(page, QStringLiteral(R"JS(
const code = vxcore.contentContainer.querySelector('pre > code');
const wrapper = code.closest('.code-toolbar');
const collapse = wrapper.querySelector('.vx-collapse-btn');
collapse.click();
return {copy: !!wrapper.querySelector('.vx-copy-btn'), collapsed: wrapper.classList.contains('vx-collapsed'),
  source: code.textContent, expanded: collapse.getAttribute('aria-expanded'),
  wrappers: vxcore.contentContainer.querySelectorAll('.code-toolbar').length};
)JS"),
                     result);
  QVERIFY(result.value(QStringLiteral("copy")).toBool());
  QVERIFY(result.value(QStringLiteral("collapsed")).toBool());
  QCOMPARE(result.value(QStringLiteral("source")).toString(),
           QStringLiteral("one\ntwo\nthree\nfour\n"));
  QCOMPARE(result.value(QStringLiteral("expanded")).toString(), QStringLiteral("false"));
  QCOMPARE(result.value(QStringLiteral("wrappers")).toInt(), 1);
}

void TestMarkdownViewerJs::testCodeHighlight_terminalRecovery_data() {
  QTest::addColumn<QString>("failure");
  for (const auto *name :
       {"error", "cancelled", "range", "style", "missing-bridge", "throwing-bridge"}) {
    QTest::newRow(name) << QString::fromLatin1(name);
  }
}

void TestMarkdownViewerJs::testCodeHighlight_terminalRecovery() {
  QFETCH(QString, failure);
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupCodePage(page);
  QJsonObject result;
  const QJsonObject config{{QStringLiteral("failure"), failure}};
  evaluateNavigation(
      page,
      QStringLiteral(R"JS(
const config = %1;
const bridge = window.vxCodeHighlightBridge;
vxcore.on('codeHighlightTerminated', () => { window.vxCodeHighlightBridge = bridge; });
if (config.failure === 'missing-bridge') { delete window.vxCodeHighlightBridge; }
if (config.failure === 'throwing-bridge') {
  window.vxCodeHighlightBridge = {highlightCodeBlocks() { throw new Error('transport rejected'); }};
}
vxcore.setRenderedHtml('<pre><code class="lang-js">const x = 1;</code></pre>', 'failed');
vxcore.setRenderedHtml('<pre><code class="lang-python">print(1)</code></pre>', 'replacement');
return {queued: true};
)JS")
          .arg(QString::fromUtf8(QJsonDocument(config).toJson(QJsonDocument::Compact))),
      result);
  QJsonObject request;
  QJsonObject reply;
  if (!failure.endsWith(QStringLiteral("bridge"))) {
    takeCodeRequest(page, request);
    if (failure == QStringLiteral("range") || failure == QStringLiteral("style")) {
      reply = highlightCodeRequest(request);
      auto blocks = reply.value(QStringLiteral("blocks")).toArray();
      auto block = blocks[0].toObject();
      if (failure == QStringLiteral("range")) {
        block.insert(QStringLiteral("tokens"), QJsonArray{QJsonArray{0, 100000, 0}});
      } else {
        block.insert(QStringLiteral("styles"), QJsonArray{QStringLiteral("bad class")});
      }
      blocks[0] = block;
      reply.insert(QStringLiteral("blocks"), blocks);
    } else {
      reply = {{QStringLiteral("status"), failure},
               {QStringLiteral("error"), QStringLiteral("native termination")}};
    }
    deliverCodeResult(page, request, reply);
  }
  QJsonObject replacement;
  takeCodeRequest(page, replacement);
  if (!request.isEmpty()) {
    deliverCodeResult(page, request, reply);
    deliverCodeResult(page, request, highlightCodeRequest(request));
  }
  evaluateNavigation(page, QStringLiteral(R"JS(
return {finished: __completedGenerations, waiting: vxcore.numOfOngoingWorkers > 0,
  generation: vxcore.documentGeneration};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("finished")).toArray(), QJsonArray());
  QVERIFY(result.value(QStringLiteral("waiting")).toBool());
  QCOMPARE(result.value(QStringLiteral("generation")).toString(), QStringLiteral("replacement"));
  deliverCodeResult(page, replacement, highlightCodeRequest(replacement));
  waitForDocument(page, QStringLiteral("replacement"));
  evaluateNavigation(page, QStringLiteral(R"JS(
return {finished: __completedGenerations, failed: __failedGenerations,
  cancelled: __cancelledGenerations, events: __codeEvents,
  debt: vxcore.numOfOngoingWorkers, finishing: vxcore.finishingRound,
  toolbars: vxcore.contentContainer.querySelectorAll('.toolbar').length};
)JS"),
                     result);
  QCOMPARE(result.value(QStringLiteral("finished")).toArray(),
           QJsonArray{QStringLiteral("replacement")});
  QCOMPARE(result.value(QStringLiteral("failed")).toArray().size(),
           failure == QStringLiteral("cancelled") ? 0 : 1);
  QCOMPARE(result.value(QStringLiteral("cancelled")).toArray().size(),
           failure == QStringLiteral("cancelled") ? 1 : 0);
  QCOMPARE(result.value(QStringLiteral("events")).toArray().size(), 2);
  QCOMPARE(result.value(QStringLiteral("debt")).toInt(), 0);
  QVERIFY(!result.value(QStringLiteral("finishing")).toBool());
  QCOMPARE(result.value(QStringLiteral("toolbars")).toInt(), 1);
}

void TestMarkdownViewerJs::testCodeHighlight_codeBlockBackgroundOverrideAndFallback() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupCodePage(page, true, false);
  QJsonObject result;
  evaluateNavigation(page, QStringLiteral(R"JS(
window.vxOptions.codeBlockLineNumberEnabled = false;
const codeText = 'const x = 1;\nconst y = 2;\nconst z = 3;\nconst w = 4;\n';
vxcore.setRenderedHtml('<pre><code class="language-js">' + codeText + '</code></pre>', 'bg-test');
return {submitted: true};
)JS"),
                     result);
  QJsonObject request;
  takeCodeRequest(page, request);
  const auto reply = highlightCodeRequest(request);
  deliverCodeResult(page, request, reply);
  waitForDocument(page, QStringLiteral("bg-test"));
  // Extract the fallback hex color emitted in var(--vx-code-block-bg,#rrggbbaa).
  const QString css = reply.value(QStringLiteral("css")).toString();
  const QRegularExpression bgRe(QStringLiteral(
      "background-color:var\\(--vx-code-block-bg,(#[0-9a-fA-F]{6})[0-9a-fA-F]{2}\\)"));
  const auto match = bgRe.match(css);
  QVERIFY2(match.hasMatch(), qPrintable(css));
  const QColor fallbackColor(match.captured(1));
  QVERIFY(fallbackColor.isValid());
  const QString expectedFallback = QStringLiteral("rgb(%1, %2, %3)")
                                       .arg(fallbackColor.red())
                                       .arg(fallbackColor.green())
                                       .arg(fallbackColor.blue());

  // 1. Fallback case: --vx-code-block-bg is initial, line numbers disabled.
  evaluateNavigation(page, QStringLiteral(R"JS(
const pre = vxcore.contentContainer.querySelector('pre.vx-codeblock');
const code = pre.querySelector('code');
const wrapper = pre.closest('.code-toolbar');
return {
  gutter: pre.querySelector('.vx-code-gutter') !== null,
  numbered: pre.classList.contains('vx-code-numbered'),
  preBg: getComputedStyle(pre).backgroundColor,
  codeBg: getComputedStyle(code).backgroundColor,
  fadeBg: wrapper.style.getPropertyValue('--vx-code-bg').trim()
};
)JS"),
                     result);
  QVERIFY(!result.value(QStringLiteral("gutter")).toBool());
  QVERIFY(!result.value(QStringLiteral("numbered")).toBool());
  QCOMPARE(result.value(QStringLiteral("preBg")).toString(), expectedFallback);
  QCOMPARE(result.value(QStringLiteral("codeBg")).toString(), expectedFallback);
  QCOMPARE(result.value(QStringLiteral("fadeBg")).toString(), expectedFallback);

  // 2. Override case: theme sets --vx-code-block-bg on body.
  const QString overrideBg = QStringLiteral("rgb(45, 50, 59)");
  evaluateNavigation(page, QStringLiteral(R"JS(
document.body.style.setProperty('--vx-code-block-bg', 'rgb(45, 50, 59)');
return {updated: true};
)JS"),
                     result);
  QTRY_VERIFY_WITH_TIMEOUT(([&]() {
                             evaluateNavigation(page, QStringLiteral(R"JS(
const pre = vxcore.contentContainer.querySelector('pre.vx-codeblock');
const code = pre.querySelector('code');
const wrapper = pre.closest('.code-toolbar');
return {
  preBg: getComputedStyle(pre).backgroundColor,
  codeBg: getComputedStyle(code).backgroundColor,
  fadeBg: wrapper.style.getPropertyValue('--vx-code-bg').trim()
};
)JS"),
                                                result);
                             return result.value(QStringLiteral("fadeBg")).toString() == overrideBg;
                           })(),
                           5000);
  QCOMPARE(result.value(QStringLiteral("preBg")).toString(), overrideBg);
  QCOMPARE(result.value(QStringLiteral("codeBg")).toString(), overrideBg);
  QCOMPARE(result.value(QStringLiteral("fadeBg")).toString(), overrideBg);

  // 3. Reset back to initial: returns to KSyntax fallback color.
  evaluateNavigation(page, QStringLiteral(R"JS(
document.body.style.setProperty('--vx-code-block-bg', 'initial');
return {reset: true};
)JS"),
                     result);
  QTRY_VERIFY_WITH_TIMEOUT(([&]() {
                             evaluateNavigation(page, QStringLiteral(R"JS(
const pre = vxcore.contentContainer.querySelector('pre.vx-codeblock');
const code = pre.querySelector('code');
const wrapper = pre.closest('.code-toolbar');
return {
  preBg: getComputedStyle(pre).backgroundColor,
  codeBg: getComputedStyle(code).backgroundColor,
  fadeBg: wrapper.style.getPropertyValue('--vx-code-bg').trim()
};
)JS"),
                                                result);
                             return result.value(QStringLiteral("fadeBg")).toString() ==
                                    expectedFallback;
                           })(),
                           5000);
  QCOMPARE(result.value(QStringLiteral("preBg")).toString(), expectedFallback);
  QCOMPARE(result.value(QStringLiteral("codeBg")).toString(), expectedFallback);
  QCOMPARE(result.value(QStringLiteral("fadeBg")).toString(), expectedFallback);
}

void TestMarkdownViewerJs::testHeadingFolding_enabledAndDisabledDecoration() {
  QJSEngine engine;
  setupHeadingFolding(engine);

  auto res = engine.evaluate(QStringLiteral(
      "window.__makeHeadingFixture(); window.__mapper.setHeadingFoldingEnabled(true);"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  QCOMPARE(engine
               .evaluate(QStringLiteral(
                   "document.body.querySelectorAll('button.vx-heading-fold-toggle').length"))
               .toInt(),
           7);
  QCOMPARE(engine.evaluate(QStringLiteral("window.__adapter.headings[0].name")).toString(),
           QStringLiteral("Alpha"));
  QCOMPARE(engine
               .evaluate(QStringLiteral(
                   "window.__buttonFor(window.__nodes.alpha).getAttribute('aria-expanded')"))
               .toString(),
           QStringLiteral("true"));
  QCOMPARE(engine
               .evaluate(QStringLiteral(
                   "window.__buttonFor(window.__nodes.alpha).getAttribute('aria-label')"))
               .toString(),
           QStringLiteral("Collapse section"));

  res = engine.evaluate(QStringLiteral("window.__mapper.setHeadingFoldingEnabled(false);"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  QCOMPARE(engine
               .evaluate(QStringLiteral(
                   "document.body.querySelectorAll('section.vx-heading-fold').length"))
               .toInt(),
           0);
  QCOMPARE(engine
               .evaluate(QStringLiteral(
                   "document.body.querySelectorAll('button.vx-heading-fold-toggle').length"))
               .toInt(),
           0);
}

void TestMarkdownViewerJs::testHeadingFolding_hierarchyBoundaries() {
  QJSEngine engine;
  setupHeadingFolding(engine);
  auto res = engine.evaluate(QStringLiteral(
      "window.__makeHeadingFixture(); window.__mapper.setHeadingFoldingEnabled(true);"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));

  QCOMPARE(engine
               .evaluate(QStringLiteral("window.__nodes.child.parentNode.parentNode === "
                                        "window.__contentFor(window.__nodes.alpha)"))
               .toBool(),
           true);
  QCOMPARE(engine
               .evaluate(QStringLiteral("window.__nodes.grandchild.parentNode.parentNode === "
                                        "window.__contentFor(window.__nodes.child)"))
               .toBool(),
           true);
  QCOMPARE(engine
               .evaluate(QStringLiteral("window.__nodes.peer.parentNode.parentNode === "
                                        "window.__contentFor(window.__nodes.alpha)"))
               .toBool(),
           true);
  QCOMPARE(
      engine.evaluate(QStringLiteral("window.__contentFor(window.__nodes.peer).childNodes.length"))
          .toInt(),
      0);
  QCOMPARE(
      engine.evaluate(QStringLiteral("window.__contentFor(window.__nodes.empty).childNodes.length"))
          .toInt(),
      0);
  QCOMPARE(engine
               .evaluate(QStringLiteral(
                   "window.__nodes.beta.parentNode.parentNode === window.__nodes.container"))
               .toBool(),
           true);
  QCOMPARE(engine
               .evaluate(QStringLiteral(
                   "window.__contentFor(window.__nodes.beta).contains(window.__nodes.afterQuote)"))
               .toBool(),
           true);
  QCOMPARE(engine
               .evaluate(QStringLiteral(
                   "window.__nodes.quoted.parentNode.parentNode === window.__nodes.quote"))
               .toBool(),
           true);
}

void TestMarkdownViewerJs::testHeadingFolding_buttonOnlyAndNestedState() {
  QJSEngine engine;
  setupHeadingFolding(engine);
  auto res = engine.evaluate(QStringLiteral(R"JS(
window.__makeHeadingFixture();
window.__mapper.setHeadingFoldingEnabled(true);
window.__buttonFor(window.__nodes.child).click();
window.__buttonFor(window.__nodes.alpha).click();
window.__buttonFor(window.__nodes.alpha).click();
)JS"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  QCOMPARE(
      engine.evaluate(QStringLiteral("window.__contentFor(window.__nodes.child).hidden")).toBool(),
      true);
  QCOMPARE(engine
               .evaluate(QStringLiteral(
                   "window.__buttonFor(window.__nodes.child).getAttribute('aria-label')"))
               .toString(),
           QStringLiteral("Expand section"));

  res = engine.evaluate(QStringLiteral(R"JS(
var before = window.__contentFor(window.__nodes.alpha).hidden;
window.__nodes.alpha.click();
window.__nodes.anchor.click();
window.__headingTextClicksIgnored =
    before === window.__contentFor(window.__nodes.alpha).hidden;
)JS"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  QCOMPARE(engine.evaluate(QStringLiteral("window.__headingTextClicksIgnored")).toBool(), true);
}

void TestMarkdownViewerJs::testHeadingFolding_refreshAndStaticBootstrapAreIdempotent() {
  QJSEngine engine;
  setupHeadingFolding(engine);
  auto res = engine.evaluate(QStringLiteral(R"JS(
window.__makeHeadingFixture();
window.__mapper.setHeadingFoldingEnabled(true);
window.__mapper.updateHeadingNodes();
window.__mapper.updateHeadingNodes();
var post = document.createElement('div');
post.id = 'post-content';
document.body.appendChild(post);
post.appendChild(window.__nodes.container);
window.__HeadingFolding.bootstrapStaticPage();
window.__HeadingFolding.bootstrapStaticPage();
window.__buttonFor(window.__nodes.alpha).click();
)JS"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  QCOMPARE(
      engine.evaluate(QStringLiteral("window.__nodes.container._listeners.click.length")).toInt(),
      1);
  QCOMPARE(
      engine.evaluate(QStringLiteral("window.__contentFor(window.__nodes.alpha).hidden")).toBool(),
      true);
  QCOMPARE(engine
               .evaluate(QStringLiteral(
                   "window.__buttonFor(window.__nodes.alpha).getAttribute('aria-expanded')"))
               .toString(),
           QStringLiteral("false"));
}

void TestMarkdownViewerJs::testHeadingFolding_navigationExpandsAncestors() {
  QJSEngine engine;
  setupHeadingFolding(engine);
  auto res = engine.evaluate(QStringLiteral(R"JS(
window.__makeHeadingFixture();
window.__mapper.setHeadingFoldingEnabled(true);
window.__buttonFor(window.__nodes.child).click();
window.__buttonFor(window.__nodes.alpha).click();
window.__nodes.alpha._rect = { y: -100, top: -100, bottom: -50 };
window.__nodes.beta._rect = { y: 10, top: 10, bottom: 30 };
window.__nodes.quoted._rect = { y: 50, top: 50, bottom: 70 };
window.__currentVisibleHeading = window.__mapper.currentHeadingIndex();
window.__mapper.scrollToNode(window.__nodes.grandchild, false, false);
)JS"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  QCOMPARE(engine.evaluate(QStringLiteral("window.__currentVisibleHeading")).toInt(), 5);
  QCOMPARE(
      engine.evaluate(QStringLiteral("window.__contentFor(window.__nodes.alpha).hidden")).toBool(),
      false);
  QCOMPARE(
      engine.evaluate(QStringLiteral("window.__contentFor(window.__nodes.child).hidden")).toBool(),
      false);
  QCOMPARE(engine.evaluate(QStringLiteral("window.__nodes.grandchild._scrolledIntoView")).toBool(),
           true);
}

void TestMarkdownViewerJs::testSectionNumber_policyParity_data() {
  QTest::addColumn<QJsonArray>("headings");
  QTest::addColumn<QStringList>("expected");
  QTest::addColumn<int>("generated");
  QTest::addColumn<bool>("hasSectionNumber");
  QTest::addColumn<QString>("pattern");
  QTest::addColumn<bool>("detectHeading1ForSectionNumber");
  const auto row = [](const char *name, bool detectHeading1ForSectionNumber, const char *json,
                      const QStringList &expected, int generated, bool numbered = true,
                      const QString &pattern = QStringLiteral("1.1.")) {
    QTest::newRow(name) << QJsonDocument::fromJson(json).array() << expected << generated
                        << numbered << pattern << detectHeading1ForSectionNumber;
  };

  row("title-after-prose", true, R"JSON([[1,"Title"],[2,"A"],[3,"B"],[2,"C"]])JSON",
      {"Title", "1. A", "1.1. B", "2. C"}, 3);
  row("two-h1s", true, R"JSON([[1,"A"],[2,"B"],[1,"C"]])JSON", {"1. A", "1.1. B", "2. C"}, 3);
  row("sole-nonfirst-h1", true, R"JSON([[2,"A"],[1,"B"]])JSON", {"1.1. A", "2. B"}, 2);
  row("base-h3", true, R"JSON([[1,"Title"],[3,"A"],[3,"B"]])JSON", {"Title", "1. A", "2. B"}, 2);
  row("skipped-level", true, R"JSON([[1,"Title"],[2,"A"],[4,"B"],[2,"C"]])JSON",
      {"Title", "1. A", "1.1.1. B", "2. C"}, 3);
  row("no-headings", true, "[]", {}, 0, false);
  row("title-only", true, R"JSON([[1,"Title"]])JSON", {"Title"}, 0, false);
  row("no-suffix", true, R"JSON([[1,"Title"],[2,"A"],[3,"B"]])JSON", {"Title", "1 A", "1.1 B"}, 2,
      true, QStringLiteral("1.1"));
  row("parenthesis-suffix", true, R"JSON([[1,"Title"],[2,"A"],[3,"B"]])JSON",
      {"Title", "1) A", "1.1) B"}, 2, true, QStringLiteral("1.1)"));
  row("unknown-pattern", true, R"JSON([[2,"A"],[3,"B"]])JSON", {"1. A", "1.1. B"}, 2, true,
      QStringLiteral("unknown"));
  row("empty-pattern", true, R"JSON([[2,"A"],[3,"B"]])JSON", {"1. A", "1.1. B"}, 2, true,
      QString());

  for (int count = 1; count <= 4; ++count) {
    QJsonArray headings;
    headings.append(QJsonArray{1, QStringLiteral("Title")});
    QStringList names{QStringLiteral("Title")};
    for (int i = 1; i <= count; ++i) {
      const QString name = QStringLiteral("%1. Authored").arg(i);
      headings.append(QJsonArray{2, name});
      names.append(name);
    }
    QTest::newRow(qPrintable(QStringLiteral("short-authored-%1").arg(count)))
        << headings << names << 0 << true << QStringLiteral("1.1.") << true;
  }
  row("five-match-sixth-mismatch", true,
      R"JSON([[1,"Title"],[2,"1. A"],[2,"2. B"],[2,"3. C"],[2,"4. D"],[2,"5. E"],[2,"F"]])JSON",
      {"Title", "1. A", "2. B", "3. C", "4. D", "5. E", "F"}, 0);
  row("fourth-mismatch-keeps-authored-prefixes", true,
      R"JSON([[1,"Title"],[2,"1. A"],[2,"2. B"],[2,"3. C"],[2,"D"],[2,"5. E"],[2,"6. F"]])JSON",
      {"Title", "1. 1. A", "2. 2. B", "3. 3. C", "4. D", "5. 5. E", "6. 6. F"}, 6);
  row("mixed-authored-styles", true,
      R"JSON([[2,"1 Intro"],[2,"1. Intro"],[2,"1) Intro"],[2,"1.2. Intro"],[2,"1.2) Intro"]])JSON",
      {"1 Intro", "1. Intro", "1) Intro", "1.2. Intro", "1.2) Intro"}, 0, true,
      QStringLiteral("1.1)"));
  row("numeric-only", true, R"JSON([[2,"0"],[2,"1."],[2,"1)"],[2,"1.2"],[2,"1.2)"]])JSON",
      {"0", "1.", "1)", "1.2", "1.2)"}, 0);
  row("leading-unicode-space", true, R"JSON([[2,"\u20030 Intro"],[3,"\t1.2 Detail"]])JSON",
      {QString(QChar(0x2003)) + QStringLiteral("0 Intro"), QStringLiteral("\t1.2 Detail")}, 0);
  row("nonleading-numeric-prefix", true, R"JSON([[2,"v1.2 Intro"]])JSON", {"1. v1.2 Intro"}, 1);
  row("missing-prefix-separator", true, R"JSON([[2,"1.2Intro"]])JSON", {"1. 1.2Intro"}, 1);
  row("empty-prefix-component", true, R"JSON([[2,"1.. Intro"]])JSON", {"1. 1.. Intro"}, 1);
  row("placeholders-before-title-and-base", true,
      R"JSON([[1,"[EMPTY]",true],[1,"Title"],[2,"[EMPTY]",true],[3,"A"]])JSON", {"Title", "1. A"},
      1);
  row("placeholders-do-not-break-authored-sample", true,
      R"JSON([[1,"Title"],[2,"1. A"],[3,"[EMPTY]",true],[4,"1.1.1. B"]])JSON",
      {"Title", "1. A", "1.1.1. B"}, 0);
  row("placeholders-do-not-advance-counters", true,
      R"JSON([[1,"Title"],[2,"A"],[3,"[EMPTY]",true],[4,"B"],[2,"C"]])JSON",
      {"Title", "1. A", "1.1.1. B", "2. C"}, 3);
  row("real-empty-name-participates", true,
      R"JSON([[1,"Title"],[2,"1. A"],[3,"[EMPTY]",true],[4,"[EMPTY]"]])JSON",
      {"Title", "1. 1. A", "1.1.1. [EMPTY]"}, 2);
  row("only-placeholders", true, R"JSON([[1,"[EMPTY]",true],[2,"[EMPTY]",true]])JSON", {}, 0,
      false);
  row("invalid-levels-are-not-headings", true,
      R"JSON([[0,"Invalid"],[1,"Title"],[-1,"Invalid"],[2,"A"]])JSON", {"Title", "1. A"}, 1);

  row("detection-off-title", false, R"JSON([[1,"Title"],[2,"A"],[3,"B"],[2,"C"]])JSON",
      {"1. Title", "1.1. A", "1.1.1. B", "1.2. C"}, 4);
  row("detection-off-title-only", false, R"JSON([[1,"Title"]])JSON", {"1. Title"}, 1);
  row("detection-off-placeholders", false,
      R"JSON([[1,"[EMPTY]",true],[1,"Title"],[2,"[EMPTY]",true],[3,"A"]])JSON",
      {"1. Title", "1.1.1. A"}, 2);
  row("detection-off-authored", false, R"JSON([[1,"1. Title"],[2,"1.1. A"]])JSON",
      {"1. Title", "1.1. A"}, 0);
  row("detection-off-no-h1", false, R"JSON([[2,"A"],[3,"B"],[2,"C"]])JSON",
      {"1. A", "1.1. B", "2. C"}, 3);
  row("detection-on-no-h1", true, R"JSON([[2,"A"],[3,"B"],[2,"C"]])JSON",
      {"1. A", "1.1. B", "2. C"}, 3);
  row("detection-off-two-h1s", false, R"JSON([[1,"A"],[2,"B"],[1,"C"]])JSON",
      {"1. A", "1.1. B", "2. C"}, 3);
}

void TestMarkdownViewerJs::testSectionNumber_policyParity() {
  QFETCH(QJsonArray, headings);
  QFETCH(QStringList, expected);
  QFETCH(int, generated);
  QFETCH(bool, hasSectionNumber);
  QFETCH(QString, pattern);
  QFETCH(bool, detectHeading1ForSectionNumber);

  struct Heading {
    int m_level;
    QString m_name;
    bool m_isPlaceholder;
  };
  QVector<Heading> cppHeadings;
  int maximumLevel = 0;
  for (const auto &value : headings) {
    const auto heading = value.toArray();
    cppHeadings.append({heading[0].toInt(), heading[1].toString(), heading[2].toBool()});
    if (!cppHeadings.last().m_isPlaceholder) {
      maximumLevel = qMax(maximumLevel, cppHeadings.last().m_level);
    }
  }
  const auto analysis =
      vnotex::SectionNumberUtils::analyze(cppHeadings, detectHeading1ForSectionNumber);
  QVector<int> numbers(maximumLevel + 1, 0);
  QStringList cppNames;
  int cppGenerated = 0;
  for (int i = 0; i < cppHeadings.size(); ++i) {
    const auto &heading = cppHeadings[i];
    if (heading.m_isPlaceholder || heading.m_level <= 0) {
      continue;
    }
    QString name = heading.m_name;
    if (!analysis.m_skip && i >= analysis.m_firstNumberedHeading) {
      vnotex::SectionNumberUtils::increaseSectionNumber(numbers, heading.m_level,
                                                        analysis.m_baseLevel);
      name.prepend(vnotex::SectionNumberUtils::joinSectionNumber(numbers, pattern) +
                   QLatin1Char(' '));
      ++cppGenerated;
    }
    cppNames.append(name);
  }
  QCOMPARE(cppNames, expected);
  QCOMPARE(cppGenerated, generated);

  QJSEngine engine;
  setupSectionNumber(engine);
  auto res = engine.evaluate(
      QStringLiteral("__makeSectionFixture(%1);")
          .arg(QString::fromUtf8(QJsonDocument(headings).toJson(QJsonDocument::Compact))));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  engine.globalObject().setProperty(QStringLiteral("__pattern"), pattern);
  engine.globalObject().setProperty(QStringLiteral("__detectHeading1"),
                                    detectHeading1ForSectionNumber);
  res = engine.evaluate(
      QStringLiteral("__sectionNumber.apply(__container, { enabled: true, pattern: __pattern, "
                     "detectHeading1ForSectionNumber: __detectHeading1 });"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  QCOMPARE(res.toBool(), hasSectionNumber);
  QCOMPARE(engine.evaluate(QStringLiteral("__container.__vxHasSectionNumber")).toBool(),
           hasSectionNumber);
  const auto jsNames =
      engine.evaluate(QStringLiteral("__sectionNames()")).toVariant().toStringList();
  QCOMPARE(jsNames, expected);
  QCOMPARE(jsNames, cppNames);
  QCOMPARE(
      engine
          .evaluate(QStringLiteral("__container.querySelectorAll('span.vx-section-number').length"))
          .toInt(),
      generated);
}

void TestMarkdownViewerJs::testSectionNumber_reapplicationPreservesDom() {
  QJSEngine engine;
  setupSectionNumber(engine);
  auto res = engine.evaluate(QStringLiteral(R"JS(
__makeSectionFixture([[1, 'Title'], [2, 'Alpha']]);
var heading = __sectionHeadings[1];
heading.setAttribute('data-source-line', '9');
heading.textContent = '';
var text = document.createTextNode('Alpha ');
heading.appendChild(text);
var link = add(heading, 'a', '', 'Link');
link.setAttribute('href', '#heading-0');
heading.appendChild(document.createTextNode(' '));
var emphasis = add(heading, 'em', '', 'Detail');
var authored = add(heading, 'span', '', ' authored', 'vx-section-number');
var originalChildren = heading.childNodes.slice();
var linkClicks = 0;
link.addEventListener('click', function() { ++linkClicks; });
__sectionHeadings.push(add(add(__container, 'blockquote'), 'h3', 'nested', 'Nested'));
__sectionHeadings.push(add(add(__container, 'div'), 'h2', 'peer', 'Peer'));
var outside = add(document.body, 'h1', 'outside', 'Outside');
var code = add(add(__container, 'pre'), 'code', '', '# Not a heading');
var toc = add(add(__container, 'nav'), 'a', '', 'Title');
toc.setAttribute('href', '#heading-0');
__sectionNumber.apply(__container, { enabled: true, pattern: '1.1.', detectHeading1ForSectionNumber: true });
)JS"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));

  const QStringList originalNames{"Title", "Alpha Link Detail authored", "Nested", "Peer"};
  const QStringList dottedNames{"Title", "1. Alpha Link Detail authored", "1.1. Nested", "2. Peer"};
  const auto check = [&](const QStringList &names, bool numbered, int spanCount) {
    QCOMPARE(engine.evaluate(QStringLiteral("__sectionNames()")).toVariant().toStringList(), names);
    QCOMPARE(engine.evaluate(QStringLiteral("__container.__vxHasSectionNumber")).toBool(),
             numbered);
    // Count authored and generated spans together: class collisions must survive restoration.
    QCOMPARE(engine
                 .evaluate(QStringLiteral(
                     "__container.querySelectorAll('span.vx-section-number').length"))
                 .toInt(),
             spanCount);
  };
  check(dottedNames, true, 4);
  res = engine.evaluate(QStringLiteral(R"JS(
__sectionNumber.apply(__container, { enabled: true, pattern: '1.1.', detectHeading1ForSectionNumber: true });
__sectionNumber.apply(__container, { enabled: true, pattern: '1.1.', detectHeading1ForSectionNumber: true });
)JS"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  check(dottedNames, true, 4);

  res =
      engine.evaluate(QStringLiteral("__sectionNumber.apply(__container, { enabled: true, pattern: "
                                     "'1.1)', detectHeading1ForSectionNumber: true });"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  check({"Title", "1) Alpha Link Detail authored", "1.1) Nested", "2) Peer"}, true, 4);
  QVERIFY(engine
              .evaluate(QStringLiteral("originalChildren.every(function(node, index) { "
                                       "return heading.childNodes[index + 1] === node; })"))
              .toBool());
  res = engine.evaluate(QStringLiteral(R"JS(
var ownedSpans = __sectionHeadings.map(function(node) { return node.__vxSectionNumberSpan; })
                                .filter(function(node) { return !!node; });
__sectionNumber.apply(__container, { enabled: false, pattern: '1.1)', detectHeading1ForSectionNumber: true });
link.click();
)JS"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  check(originalNames, false, 1);
  QVERIFY(engine
              .evaluate(QStringLiteral(
                  "ownedSpans.every(function(node) { return node.parentNode === null; })"))
              .toBool());
  QVERIFY(engine
              .evaluate(QStringLiteral("heading.childNodes.length === originalChildren.length && "
                                       "originalChildren.every(function(node, index) { return "
                                       "heading.childNodes[index] === node; })"))
              .toBool());

  res = engine.evaluate(QStringLiteral(R"JS(
__sectionNumber.apply(__container, { enabled: true, pattern: '1.1.', detectHeading1ForSectionNumber: true });
link.click();
)JS"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  check(dottedNames, true, 4);
  QCOMPARE(engine.evaluate(QStringLiteral("linkClicks")).toInt(), 2);
  QCOMPARE(engine.evaluate(QStringLiteral("heading.id")).toString(), QStringLiteral("heading-1"));
  QCOMPARE(engine.evaluate(QStringLiteral("heading.getAttribute('data-source-line')")).toString(),
           QStringLiteral("9"));
  QCOMPARE(engine.evaluate(QStringLiteral("link.getAttribute('href')")).toString(),
           QStringLiteral("#heading-0"));
  QVERIFY(engine
              .evaluate(QStringLiteral(
                  "text.parentNode === heading && link.parentNode === heading && "
                  "emphasis.parentNode === heading && authored.parentNode === heading"))
              .toBool());
  QCOMPARE(engine.evaluate(QStringLiteral("outside.textContent")).toString(),
           QStringLiteral("Outside"));
  QCOMPARE(engine.evaluate(QStringLiteral("code.textContent")).toString(),
           QStringLiteral("# Not a heading"));
  QCOMPARE(engine.evaluate(QStringLiteral("toc.textContent")).toString(), QStringLiteral("Title"));

  res = engine.evaluate(QStringLiteral("__sectionNumber.apply(__container);"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  QCOMPARE(res.toBool(), false);
  check(originalNames, false, 1);
  res = engine.evaluate(QStringLiteral("__sectionNumber.apply(null, { enabled: true });"));
  QVERIFY2(!res.isError(), qPrintable(res.toString()));
  QCOMPARE(res.toBool(), false);
}

void TestMarkdownViewerJs::testSectionNumber_renderLifecycleAndFolding() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page);
  QString error;
  QString script;
  for (const auto *name : {"vxworker.js", "sectionnumber.js", "nodelinemapper.js"}) {
    script += readFile(webDir() + QStringLiteral("/js/") + QLatin1String(name), &error) +
              QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  script += QStringLiteral(R"JS(
window.__sectionPublications = [];
window.__sectionFinishes = [];
window.__optionCallbacks = [];
vxMarkdownAdapter.sectionNumberOptions = {enabled: true, pattern: '1.1)', detectHeading1ForSectionNumber: true};
vxMarkdownAdapter.sectionNumberOptionsChanged = {connect(callback) { __optionCallbacks.push(callback); }};
vxMarkdownAdapter.setHeadings = function(headings, hasSectionNumber) {
  this.headings = headings; this.hasSectionNumber = hasSectionNumber;
  __sectionPublications.push(headings.map(heading => heading.name));
};
vxMarkdownAdapter.setCurrentHeadingAnchor = function() {};
vxMarkdownAdapter.setTopLineNumber = function() {};
const completed = vxMarkdownAdapter.setWorkFinished;
vxMarkdownAdapter.setWorkFinished = function(generation) {
  completed(generation);
  __sectionFinishes.push({generation, names: this.headings.map(heading => heading.name),
    numbered: this.hasSectionNumber});
};
window.__setSectionOptions = function(enabled, pattern, detectHeading1ForSectionNumber) {
  vxMarkdownAdapter.sectionNumberOptions = {enabled, pattern, detectHeading1ForSectionNumber};
  __optionCallbacks.forEach(callback => callback());
};
vxcore.nodeLineMapper = new NodeLineMapper(vxcore, vxcore.contentContainer);
vxcore.setHeadingFoldingEnabled(true);
return {ready: true};
)JS");
  QJsonObject result;
  evaluateNavigation(page, script, result);
  const auto markdown =
      QStringLiteral("# Title\n\n## [Alpha](#detail)\n\n### Detail\n\nBody\n\n## Beta");
  renderNavigationDocument(page, markdown, QStringLiteral("sections-1"));
  evaluateNavigation(page, QStringLiteral(R"JS(
window.__inlineLink = document.querySelector('#alpha a:not(.vx-header-anchor)');
const button = document.querySelector('#alpha .vx-heading-fold-toggle');
button.click();
const folded = document.getElementById(button.getAttribute('aria-controls')).hidden;
vxcore.scrollToAnchor('detail');
return {finished: __sectionFinishes[0], anchors: vxMarkdownAdapter.headings.map(heading => heading.anchor),
  folded, expanded: !document.getElementById(button.getAttribute('aria-controls')).hidden,
  sourceLines: Array.from(vxcore.contentContainer.querySelectorAll('h1,h2,h3'), node => Number(node.dataset.sourceLine))};
)JS"),
                     result);
  QCOMPARE(
      result.value(QStringLiteral("finished")).toObject().value(QStringLiteral("names")).toArray(),
      QJsonArray::fromStringList({"Title", "1) Alpha", "1.1) Detail", "2) Beta"}));
  QVERIFY(result.value(QStringLiteral("finished"))
              .toObject()
              .value(QStringLiteral("numbered"))
              .toBool());
  QCOMPARE(result.value(QStringLiteral("anchors")).toArray(),
           QJsonArray::fromStringList({"title", "alpha", "detail", "beta"}));
  QCOMPARE(result.value(QStringLiteral("sourceLines")).toArray(), QJsonArray({0, 2, 4, 8}));
  QVERIFY(result.value(QStringLiteral("folded")).toBool());
  QVERIFY(result.value(QStringLiteral("expanded")).toBool());
  struct Transition {
    bool enabled;
    QString pattern;
    bool detectHeading1;
    QStringList names;
  };
  const QVector<Transition> transitions{
      {true, QStringLiteral("1.1"), true, {"Title", "1 Alpha", "1.1 Detail", "2 Beta"}},
      {false, QStringLiteral("1.1"), true, {"Title", "Alpha", "Detail", "Beta"}},
      {true, QStringLiteral("1.1."), true, {"Title", "1. Alpha", "1.1. Detail", "2. Beta"}},
      {true,
       QStringLiteral("1.1."),
       false,
       {"1. Title", "1.1. Alpha", "1.1.1. Detail", "1.2. Beta"}},
      {true, QStringLiteral("1.1."), true, {"Title", "1. Alpha", "1.1. Detail", "2. Beta"}}};
  for (const auto &transition : transitions) {
    const QJsonObject options{{QStringLiteral("enabled"), transition.enabled},
                              {QStringLiteral("pattern"), transition.pattern},
                              {QStringLiteral("detectHeading1"), transition.detectHeading1}};
    evaluateNavigation(
        page,
        QStringLiteral(R"JS(
const options = %1;
const publications = __sectionPublications.length;
__setSectionOptions(options.enabled, options.pattern, options.detectHeading1);
return {names: vxMarkdownAdapter.headings.map(heading => heading.name), numbered: vxMarkdownAdapter.hasSectionNumber,
  publications: __sectionPublications.length - publications, finishes: __sectionFinishes.length,
  buttons: vxcore.contentContainer.querySelectorAll('.vx-heading-fold-toggle').length,
  numbers: vxcore.contentContainer.querySelectorAll('.vx-section-number').length,
  anchors: vxMarkdownAdapter.headings.map(heading => heading.anchor),
  linkPreserved: __inlineLink === document.querySelector('#alpha a:not(.vx-header-anchor)') && __inlineLink.getAttribute('href') === '#detail'};
)JS")
            .arg(QString::fromUtf8(QJsonDocument(options).toJson(QJsonDocument::Compact))),
        result);
    QCOMPARE(result.value(QStringLiteral("names")).toArray(),
             QJsonArray::fromStringList(transition.names));
    QCOMPARE(result.value(QStringLiteral("numbered")).toBool(), transition.enabled);
    QCOMPARE(result.value(QStringLiteral("publications")).toInt(), 1);
    QCOMPARE(result.value(QStringLiteral("finishes")).toInt(), 1);
    QCOMPARE(result.value(QStringLiteral("buttons")).toInt(), 4);
    QCOMPARE(result.value(QStringLiteral("numbers")).toInt(),
             transition.enabled ? (transition.detectHeading1 ? 3 : 4) : 0);
    QCOMPARE(result.value(QStringLiteral("anchors")).toArray(),
             QJsonArray::fromStringList({"title", "alpha", "detail", "beta"}));
    QVERIFY(result.value(QStringLiteral("linkPreserved")).toBool());
  }
  for (bool enabled : {false, true}) {
    evaluateNavigation(page,
                       QStringLiteral(R"JS(
vxcore.setHeadingFoldingEnabled(%1);
return {names: vxMarkdownAdapter.headings.map(heading => heading.name),
  buttons: vxcore.contentContainer.querySelectorAll('.vx-heading-fold-toggle').length};
)JS")
                           .arg(enabled ? QStringLiteral("true") : QStringLiteral("false")),
                       result);
    QCOMPARE(result.value(QStringLiteral("names")).toArray(),
             QJsonArray::fromStringList({"Title", "1. Alpha", "1.1. Detail", "2. Beta"}));
    QCOMPARE(result.value(QStringLiteral("buttons")).toInt(), enabled ? 4 : 0);
  }
  for (int round = 2; round <= 3; ++round) {
    renderNavigationDocument(page, markdown, QStringLiteral("sections-%1").arg(round));
    evaluateNavigation(page, QStringLiteral(R"JS(
return {finished: __sectionFinishes[__sectionFinishes.length - 1],
  buttons: vxcore.contentContainer.querySelectorAll('.vx-heading-fold-toggle').length};
)JS"),
                       result);
    QCOMPARE(result.value(QStringLiteral("finished"))
                 .toObject()
                 .value(QStringLiteral("names"))
                 .toArray(),
             QJsonArray::fromStringList({"Title", "1. Alpha", "1.1. Detail", "2. Beta"}));
    QCOMPARE(result.value(QStringLiteral("buttons")).toInt(), 4);
  }
  evaluateNavigation(page, QStringLiteral("__setSectionOptions(false, '1.1.', true); return {};"),
                     result);
  renderNavigationDocument(page, markdown, QStringLiteral("sections-4"));
  evaluateNavigation(page, QStringLiteral("return __sectionFinishes[3];"), result);
  QCOMPARE(result.value(QStringLiteral("names")).toArray(),
           QJsonArray::fromStringList({"Title", "Alpha", "Detail", "Beta"}));
  QVERIFY(!result.value(QStringLiteral("numbered")).toBool());
  for (bool detectTitle : {true, false}) {
    evaluateNavigation(page,
                       QStringLiteral("__setSectionOptions(true, '1.1.', %1); return {};")
                           .arg(detectTitle ? QStringLiteral("true") : QStringLiteral("false")),
                       result);
    renderNavigationDocument(page, QStringLiteral("# Replacement title"),
                             detectTitle ? QStringLiteral("sections-5")
                                         : QStringLiteral("sections-6"));
    evaluateNavigation(
        page, QStringLiteral("return __sectionFinishes[__sectionFinishes.length - 1];"), result);
    QCOMPARE(result.value(QStringLiteral("names")).toArray(),
             QJsonArray::fromStringList({detectTitle ? QStringLiteral("Replacement title")
                                                     : QStringLiteral("1. Replacement title")}));
    QCOMPARE(result.value(QStringLiteral("numbered")).toBool(), !detectTitle);
  }
  renderNavigationDocument(page, QString(), QStringLiteral("sections-7"));
  evaluateNavigation(page, QStringLiteral(R"JS(
return {finished: __sectionFinishes[6], completions: __sectionFinishes.length,
  empty: vxcore.contentContainer.childNodes.length === 0};
)JS"),
                     result);
  QCOMPARE(
      result.value(QStringLiteral("finished")).toObject().value(QStringLiteral("names")).toArray(),
      QJsonArray());
  QVERIFY(!result.value(QStringLiteral("finished"))
               .toObject()
               .value(QStringLiteral("numbered"))
               .toBool());
  QCOMPARE(result.value(QStringLiteral("completions")).toInt(), 7);
  QVERIFY(result.value(QStringLiteral("empty")).toBool());
}

void TestMarkdownViewerJs::testWaveDrom_json5ParserAndSanitizer() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page, false);

  QString error;
  QString script =
      QStringLiteral("window.vxOptions.protectFromXss = true;\n"
                     "const DocumentRenderer = vxcore.getWorker('document').constructor;\n");
  for (const auto *name : {"vxworker.js", "graphrenderer.js", "wavedrom/theme-default.js",
                           "wavedrom/wavedrom.min.js", "wavedrom.js"}) {
    script += readFile(webDir() + QStringLiteral("/js/") + QLatin1String(name), &error) +
              QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  script += QStringLiteral("window.WaveSkin = WaveSkin;\n");
  script += QStringLiteral(R"JS(
window.__pwned = 0;
const worker = vxcore.getWorker('wavedrom');
const WaveDromCls = worker.constructor;

// 1. JSON5 features: unquoted keys, single quotes, comments, trailing commas, hex, floats, strict JSON.
const json5Input = `
{
  // line comment
  signal: [
    { name: 'clk', wave: 'p....', period: +1, phase: -0.5, },
    /* block comment */
    { name: 'data', wave: '0<10>1', data: ['a', 'b',], },
  ],
  head: { text: '<b>Title</b> <sub>0</sub> <ins>u</ins>', tick: 0x0, },
  foot: { text: ['tspan', { class: 'h1', 'font-weight': 'bold' }, 'Footer'], tock: 1., },
  config: { hscale: .5, },
}
`;
const parsed = WaveDromCls.parseAndSanitize(json5Input);
const strictParsed = WaveDromCls.parseAndSanitize('{"signal":[{"name":"clk","wave":"p."}]}');

// 2. Assign operators (&, ~&) preserved verbatim; wave < > preserved verbatim.
const assignParsed = WaveDromCls.parseAndSanitize("{assign:[['out',['&','a',['~&','b','c']]]]}");
const assignOp1 = assignParsed.assign[0][1][0];
const assignOp2 = assignParsed.assign[0][1][2][0];

// Render valid JSON5 waveform + edge arrow + assign + numeric reg + hbounds/marks.
const container = document.createElement('div');
document.body.appendChild(container);
const renderedWave = worker.renderTextInternal(container, json5Input, 1);
const renderedAssign = worker.renderTextInternal(container, "{assign:[['out',['&','a',['~&','b','c']]]]}", 2);
const renderedEdge = worker.renderTextInternal(container,
  "{signal:[{name:'a',wave:'01.',node:'.a.'},{name:'b',wave:'0.1',node:'..b'}],edge:['a->b']}", 3);
const renderedReg = worker.renderTextInternal(container,
  "{reg:[{bits:8, name:165}], config:{bits:8}}", 4);
const renderedBounds = worker.renderTextInternal(container,
  "{signal:[{name:'clk',wave:'p.....'}], config:{hbounds:[1,3], marks:false}}", 5);
const waveSvg = renderedWave ? renderedWave.querySelector('svg') : null;
const assignSvg = renderedAssign ? renderedAssign.querySelector('svg') : null;
const edgeSvg = renderedEdge ? renderedEdge.querySelector('svg') : null;
const regSvg = renderedReg ? renderedReg.querySelector('svg') : null;
const boundsSvg = renderedBounds ? renderedBounds.querySelector('svg') : null;
const hasSubBaseline = waveSvg ? Boolean(waveSvg.querySelector('tspan[baseline-shift="sub"]')) : false;
const hasUnderline = waveSvg ? Boolean(waveSvg.querySelector('tspan[text-decoration="underline"]')) : false;
const s1Path = waveSvg ? waveSvg.querySelector('path.s1') : null;
const waveStrokePreserved = Boolean(s1Path) && s1Path.getAttribute('fill') === 'none'
    && Boolean(s1Path.getAttribute('stroke')) && s1Path.getAttribute('stroke') !== 'none';
const hasArrowMarker = edgeSvg ? Array.from(edgeSvg.querySelectorAll('path')).some(
    (p) => (p.getAttribute('marker-end') || '').indexOf('url(#') === 0) : false;
const regText = regSvg ? regSvg.textContent : '';
const regRenderedBits = regText.indexOf('165') === -1
    && regText.indexOf('1') >= 0 && regText.indexOf('0') >= 0;
const boundsParsed = WaveDromCls.parseAndSanitize("{signal:[{name:'clk',wave:'p.....'}], config:{hbounds:[1,3], marks:false}}");
const boundsPreserved = Boolean(boundsSvg)
    && Array.isArray(boundsParsed.config.hbounds)
    && boundsParsed.config.hbounds[0] === 1 && boundsParsed.config.hbounds[1] === 3
    && boundsParsed.config.marks === false;

// Multi-diagram read-mode renderOne() at indices 0 and 1: diagram 1 must retain skin styles.
const readDiagSrc = "{head:{text:['tspan',{class:'h1'},'Heading']},signal:[{name:'clk',wave:'p.'}]}";
for (let idx = 0; idx < 2; ++idx) {
  const pre = document.createElement('pre');
  const code = document.createElement('code');
  code.textContent = readDiagSrc;
  pre.appendChild(code);
  vxcore.contentContainer.appendChild(pre);
  worker.passActive = true;
  worker.pendingNodes = new Set([idx]);
  worker.renderOne(code, idx);
}
const readSvgs = vxcore.contentContainer.querySelectorAll('.vx-wavedrom-graph svg');
const secondSvg = readSvgs.length >= 2 ? readSvgs[1] : null;
const secondH1 = secondSvg ? secondSvg.querySelector('tspan.h1') : null;
const secondS1 = secondSvg ? secondSvg.querySelector('path.s1') : null;
const secondReadSkinPreserved = Boolean(secondH1) && Boolean(secondS1)
    && parseFloat(secondH1.getAttribute('font-size') || '0') >= 20
    && Boolean(secondH1.getAttribute('fill'))
    && secondS1.getAttribute('fill') === 'none'
    && Boolean(secondS1.getAttribute('stroke')) && secondS1.getAttribute('stroke') !== 'none';
// 3. Exploit & DoS rejections.
const mustReject = [
  // Exact GHSA-7c6h-3qw2-4m6w PoC shape.
  "({signal:[{name:'clk',wave:'p....'}], _:(function(){ window.__pwned = 1; })()})",
  "(function(){ window.__pwned = 2; })()",
  "{signal: new Function('window.__pwned = 3')()}",
  "[1, 2, 3]",
  "'just a string'",
  "{signal:[{wave:'p', period: Infinity}]}",
  "{signal:[{wave:'" + 'p'.repeat(2000) + "', period: 16}], config:{hscale: 16}}",
  "{reg:[{bits:1, name:'x'}], config:{bits:32, lanes:64}}",
  "{reg:[{bits:64}], config:{lanes:64}}",
  '['.repeat(200) + ']'.repeat(200),
];
const rejected = mustReject.map((src) => {
  try {
    WaveDromCls.parseAndSanitize(src);
    return false;
  } catch (_) {
    return true;
  }
});

// 4. Prototype pollution guard.
WaveDromCls.parseWaveJson('{"__proto__": {"vxPolluted": 1}, "signal": []}');
const polluted = ({}).vxPolluted !== undefined;

return {
  wavePreserved: parsed.signal[1].wave,
  strictOk: strictParsed.signal[0].name === 'clk',
  assignOp1: assignOp1,
  assignOp2: assignOp2,
  waveRendered: Boolean(waveSvg),
  assignRendered: Boolean(assignSvg),
  hasSubBaseline: hasSubBaseline,
  hasUnderline: hasUnderline,
  waveStrokePreserved: waveStrokePreserved,
  hasArrowMarker: hasArrowMarker,
  regRenderedBits: regRenderedBits,
  boundsPreserved: boundsPreserved,
  secondReadSkinPreserved: secondReadSkinPreserved,
  allRejected: rejected.every(Boolean),
  pwned: window.__pwned,
  polluted: polluted
};
)JS");

  QJsonObject result;
  evaluateNavigation(page, script, result);
  QCOMPARE(result.value(QStringLiteral("wavePreserved")).toString(), QStringLiteral("0<10>1"));
  QVERIFY(result.value(QStringLiteral("strictOk")).toBool());
  QCOMPARE(result.value(QStringLiteral("assignOp1")).toString(), QStringLiteral("&"));
  QCOMPARE(result.value(QStringLiteral("assignOp2")).toString(), QStringLiteral("~&"));
  QVERIFY(result.value(QStringLiteral("waveRendered")).toBool());
  QVERIFY(result.value(QStringLiteral("assignRendered")).toBool());
  QVERIFY(result.value(QStringLiteral("hasSubBaseline")).toBool());
  QVERIFY(result.value(QStringLiteral("hasUnderline")).toBool());
  QVERIFY(result.value(QStringLiteral("waveStrokePreserved")).toBool());
  QVERIFY(result.value(QStringLiteral("hasArrowMarker")).toBool());
  QVERIFY(result.value(QStringLiteral("regRenderedBits")).toBool());
  QVERIFY(result.value(QStringLiteral("boundsPreserved")).toBool());
  QVERIFY(result.value(QStringLiteral("secondReadSkinPreserved")).toBool());
  QVERIFY(result.value(QStringLiteral("allRejected")).toBool());
  QCOMPARE(result.value(QStringLiteral("pwned")).toInt(), 0);
  QVERIFY(!result.value(QStringLiteral("polluted")).toBool());
}

void TestMarkdownViewerJs::testWaveDrom_serializationXssNeutralized() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page, false);

  QString error;
  QString script =
      QStringLiteral("window.vxOptions.protectFromXss = true;\n"
                     "const DocumentRenderer = vxcore.getWorker('document').constructor;\n");
  for (const auto *name : {"vxworker.js", "graphrenderer.js", "wavedrom/theme-default.js",
                           "wavedrom/wavedrom.min.js", "wavedrom.js"}) {
    script += readFile(webDir() + QStringLiteral("/js/") + QLatin1String(name), &error) +
              QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  script += QStringLiteral("window.WaveSkin = WaveSkin;\n");
  script += QStringLiteral(R"JS(
window.__xss = 0;
const worker = vxcore.getWorker('wavedrom');
const container = document.createElement('div');
document.body.appendChild(container);

const payloads = [
  // Literal markup in head.text, foot.text, signal.name, config.fontfamily, head.tick.
  `{
    head: { text: '<img src=x onerror="window.__xss=1">', tick: '<img src=x onerror="window.__xss=2">' },
    foot: { text: '<svg onload="window.__xss=3">' },
    config: { fontfamily: 'sans" onload="window.__xss=4' },
    signal: [{ name: '<img src=x onerror="window.__xss=5">', wave: 'p.' }]
  }`,
  // Attribute quote breakout in allowed tspan JsonML.
  `{
    head: { text: ['tspan', { class: 'h1" onload="window.__xss=6' }, 'safe'] },
    signal: [{ name: 'clk', wave: 'p.' }]
  }`,
  // Non-tspan JsonML array injection.
  `{
    head: { text: ['img', { src: 'x', onerror: 'window.__xss=7' }] },
    signal: [{ name: ['script', 'window.__xss=8'], wave: 'p.' }]
  }`,
  // Malformed assign operator array (module 21 ["title", name] sink).
  `{
    assign: [['out', [['img', { src: 'x', onerror: 'window.__xss=9' }], 'in']]]
  }`
];

let renderedCount = 0;
for (let i = 0; i < payloads.length; ++i) {
  // Exercise renderTextInternal (Edit mode preview path).
  const preview = worker.renderTextInternal(container, payloads[i], i + 10);
  if (preview) { renderedCount++; }
  // Exercise renderOne (Read mode path).
  const pre = document.createElement('pre');
  const code = document.createElement('code');
  code.textContent = payloads[i];
  pre.appendChild(code);
  vxcore.contentContainer.appendChild(pre);
  worker.passActive = true;
  worker.pendingNodes = new Set([i]);
  worker.renderOne(code, i);
}

const badTags = document.querySelectorAll('img, script').length;
return {
  xss: window.__xss,
  badTags: badTags,
  renderedCount: renderedCount
};
)JS");

  QJsonObject result;
  evaluateNavigation(page, script, result);
  QCOMPARE(result.value(QStringLiteral("xss")).toInt(), 0);
  QCOMPARE(result.value(QStringLiteral("badTags")).toInt(), 0);
  // First 3 payloads sanitize and render; 4th (malformed assign operator) is rejected.
  QCOMPARE(result.value(QStringLiteral("renderedCount")).toInt(), 3);
}

void TestMarkdownViewerJs::testDiagramSanitization_ordinaryAnchorsAndNativeGraphviz() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page, false);

  QString error;
  QString script =
      QStringLiteral("window.vxOptions.protectFromXss = true;\n"
                     "const DocumentRenderer = vxcore.getWorker('document').constructor;\n");
  for (const auto *name : {"vxworker.js", "graphrenderer.js", "flowchart.js/raphael.min.js",
                           "flowchart.js/flowchart.min.js", "flowchartjs.js", "graphviz.js"}) {
    script += readFile(webDir() + QStringLiteral("/js/") + QLatin1String(name), &error) +
              QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  script += QStringLiteral(R"JS(
window.__xss = 0;

// 1. Flowchart.js linked diagram (shipped markdown_guide.md example + javascript: link).
const flowSrc = [
  'st=>start: Start:>http://www.google.com[blank]',
  'e=>end:>http://www.google.com',
  'op1=>operation: My Operation',
  'bad=>operation: Evil:>javascript:window.__xss=1',
  'cond=>condition: Yes',
  'or No?:>http://www.google.com',
  'st->op1->bad->cond',
  'cond(yes)->e',
  'cond(no)->op1'
].join('\n');
const flowPre = document.createElement('pre');
const flowCode = document.createElement('code');
flowCode.textContent = flowSrc;
flowPre.appendChild(flowCode);
vxcore.contentContainer.appendChild(flowPre);
const flowWorker = vxcore.getWorker('flowchartjs');
flowWorker.passActive = true;
flowWorker.pendingNodes = new Set([0]);
flowWorker.renderOne(flowCode, 0);
const flowSvg = vxcore.contentContainer.querySelector('.vx-flowchartjs-graph svg');
const flowText = flowSvg ? flowSvg.textContent : '';
const flowAnchors = flowSvg ? Array.from(flowSvg.querySelectorAll('a')) : [];
const flowHrefs = flowAnchors.map(a => a.getAttribute('href') || a.getAttribute('xlink:href') || '');
const hasJsHref = flowHrefs.some(h => /^javascript:/i.test(h));
const hasGoogleHref = flowHrefs.some(h => h.indexOf('http://www.google.com') === 0);

// 2. Relative href under file:// base URL must be unwrapped (cannot resolve to file:).
const svgNs = 'http://www.w3.org/2000/svg';
const testSvg = document.createElementNS(svgNs, 'svg');
const relAnchor = document.createElementNS(svgNs, 'a');
relAnchor.setAttribute('href', 'relative.svg');
const relRect = document.createElementNS(svgNs, 'rect');
relRect.setAttribute('id', 'kept-rect');
relAnchor.appendChild(relRect);
const okAnchor = document.createElementNS(svgNs, 'a');
okAnchor.setAttribute('href', 'https://example.com/ok');
const okText = document.createElementNS(svgNs, 'text');
okText.textContent = 'ok';
okAnchor.appendChild(okText);
testSvg.appendChild(relAnchor);
testSvg.appendChild(okAnchor);
DocumentRenderer.sanitizeDiagramSvg(testSvg, false);
const relUnwrapped = testSvg.querySelectorAll('a').length === 1
    && Boolean(testSvg.querySelector('#kept-rect'))
    && testSvg.querySelector('a').getAttribute('href') === 'https://example.com/ok';

// 3. Graphviz native (renderLocal) SVG sanitization + PNG preservation.
const gvWorker = vxcore.getWorker('graphviz');
let capturedCallback = null;
vxcore.renderGraph = function(id, idx, fmt, eng, text, cb) { capturedCallback = cb; };
const gvPre = document.createElement('pre');
const gvCode = document.createElement('code');
gvCode.classList.add('lang-dot');
gvCode.textContent = 'digraph { a -> b }';
gvPre.appendChild(gvCode);
vxcore.contentContainer.appendChild(gvPre);
gvWorker.passActive = true;
gvWorker.pendingNodes = new Set([0]);
gvWorker.format = 'svg';
gvWorker.renderLocal(gvCode, 0);
capturedCallback(gvWorker.id, 1, 'svg',
  '<svg xmlns="http://www.w3.org/2000/svg"><script>window.__xss=2</script>'
  + '<rect id="gv-rect" onload="window.__xss=3" style="stroke:#123456;fill:none;stroke-dasharray:2,2" width="10" height="10"/></svg>');
const gvSvg = vxcore.contentContainer.querySelector('.vx-graphviz-graph svg');
const gvRect = gvSvg ? gvSvg.querySelector('#gv-rect') : null;
const gvClean = Boolean(gvSvg)
    && gvSvg.querySelectorAll('script').length === 0
    && Boolean(gvRect)
    && !gvRect.hasAttribute('onload')
    && !gvRect.hasAttribute('style')
    && gvRect.getAttribute('stroke') === '#123456'
    && gvRect.getAttribute('fill') === 'none'
    && gvRect.getAttribute('stroke-dasharray') === '2,2';

const gvPrePng = document.createElement('pre');
const gvCodePng = document.createElement('code');
gvCodePng.classList.add('lang-dot');
gvCodePng.textContent = 'digraph { c -> d }';
gvPrePng.appendChild(gvCodePng);
vxcore.contentContainer.appendChild(gvPrePng);
gvWorker.passActive = true;
gvWorker.pendingNodes = new Set([1]);
gvWorker.format = 'png';
gvWorker.renderLocal(gvCodePng, 1);
capturedCallback(gvWorker.id, 2, 'png', 'iVBORw0KGgo=');
const gvPngOk = Boolean(vxcore.contentContainer.querySelector('.vx-graphviz-graph img'));

return {
  xss: window.__xss,
  flowHasStart: flowText.indexOf('Start') >= 0,
  flowHasCond: flowText.indexOf('Yes') >= 0 && flowText.indexOf('or No?') >= 0,
  flowHasEvilLabel: flowText.indexOf('Evil') >= 0,
  hasJsHref: hasJsHref,
  hasGoogleHref: hasGoogleHref,
  relUnwrapped: relUnwrapped,
  gvClean: gvClean,
  gvPngOk: gvPngOk
};
)JS");

  QJsonObject result;
  evaluateNavigation(page, script, result);
  QCOMPARE(result.value(QStringLiteral("xss")).toInt(), 0);
  QVERIFY(result.value(QStringLiteral("flowHasStart")).toBool());
  QVERIFY(result.value(QStringLiteral("flowHasCond")).toBool());
  QVERIFY(result.value(QStringLiteral("flowHasEvilLabel")).toBool());
  QVERIFY(!result.value(QStringLiteral("hasJsHref")).toBool());
  QVERIFY(result.value(QStringLiteral("hasGoogleHref")).toBool());
  QVERIFY(result.value(QStringLiteral("relUnwrapped")).toBool());
  QVERIFY(result.value(QStringLiteral("gvClean")).toBool());
  QVERIFY(result.value(QStringLiteral("gvPngOk")).toBool());
}

void TestMarkdownViewerJs::testMermaid_strictSecurityLockedUnderProtectFromXss() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page, false);

  QString error;
  QString script =
      QStringLiteral("window.vxOptions.protectFromXss = true;\n"
                     "const DocumentRenderer = vxcore.getWorker('document').constructor;\n");
  for (const auto *name :
       {"vxworker.js", "lrucache.js", "graphcache.js", "graphrenderer.js", "mermaid.js"}) {
    script += readFile(webDir() + QStringLiteral("/js/") + QLatin1String(name), &error) +
              QLatin1Char('\n');
    QVERIFY2(error.isEmpty(), qPrintable(error));
  }
  script += QStringLiteral(R"JS(
let ordinaryOpts = null;
let protectedOpts = null;
window.mermaid = { initialize: function(opts) { ordinaryOpts = opts; } };
const worker = vxcore.getWorker('mermaid');
worker.initializeRenderer();

window.vxOptions.protectedView = true;
window.mermaid = { initialize: function(opts) { protectedOpts = opts; } };
worker.initializeRenderer();
window.vxOptions.protectedView = false;
window.vxOptions.protectFromXss = false;
window.vxOptions.strictDocument = true;
let documentOpts = null;
window.mermaid = { initialize: function(opts) { documentOpts = opts; } };
worker.initializeRenderer();

return {
  documentStrict: documentOpts.securityLevel === 'strict' && documentOpts.htmlLabels === false
      && documentOpts.flowchart.htmlLabels === false && documentOpts.secure.includes('flowchart'),
  ordinaryStrict: ordinaryOpts && ordinaryOpts.securityLevel === 'strict',
  ordinarySecure: ordinaryOpts && Array.isArray(ordinaryOpts.secure)
      && ordinaryOpts.secure.includes('securityLevel')
      && ordinaryOpts.secure.includes('startOnLoad'),
  ordinaryKeepsHtmlLabels: ordinaryOpts && ordinaryOpts.htmlLabels === undefined,
  protectedDisablesHtmlLabels: protectedOpts && protectedOpts.htmlLabels === false
};
)JS");

  QJsonObject result;
  evaluateNavigation(page, script, result);
  QVERIFY(result.value(QStringLiteral("ordinaryStrict")).toBool());
  QVERIFY(result.value(QStringLiteral("ordinarySecure")).toBool());
  QVERIFY(result.value(QStringLiteral("ordinaryKeepsHtmlLabels")).toBool());
  QVERIFY(result.value(QStringLiteral("protectedDisablesHtmlLabels")).toBool());
  QVERIFY(result.value(QStringLiteral("documentStrict")).toBool());
}

void TestMarkdownViewerJs::testScrollDirectionAndPresentationRouting() {
  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  setupNavigationPage(page, false);

  QString error;
  QString script =
      readFile(webDir() + QStringLiteral("/js/easyaccess.js"), &error) + QLatin1Char('\n');
  QVERIFY2(error.isEmpty(), qPrintable(error));
  script += QStringLiteral(R"JS(
window.vxEasyAccess.setupViNavigation();
const calls = [];
window.scrollBy = function(dx, dy) { calls.push([dx, dy]); };
EasyAccess.scroll(true);
EasyAccess.scroll(false);
const jEvent = new KeyboardEvent('keydown', { key: 'j', keyCode: 74, which: 74 });
Object.defineProperty(jEvent, 'which', { value: 74 });
Object.defineProperty(jEvent, 'keyCode', { value: 74 });
document.dispatchEvent(jEvent);
const kEvent = new KeyboardEvent('keydown', { key: 'k', keyCode: 75, which: 75 });
Object.defineProperty(kEvent, 'which', { value: 75 });
Object.defineProperty(kEvent, 'keyCode', { value: 75 });
document.dispatchEvent(kEvent);

const presentationCalls = [];
window.vxPresentation = {
  isActive: function() { return true; },
  scroll: function(up) { presentationCalls.push(up); return true; }
};
const callsBeforePres = calls.length;
window.vxcore.scroll(true);
window.vxcore.scroll(false);

return {
  upDy: calls[0][1],
  downDy: calls[1][1],
  jDy: calls[2][1],
  kDy: calls[3][1],
  docUntouchedDuringPres: calls.length === callsBeforePres,
  presCalls: presentationCalls
};
)JS");

  QJsonObject result;
  evaluateNavigation(page, script, result);
  QVERIFY(result.value(QStringLiteral("upDy")).toInt() < 0);
  QVERIFY(result.value(QStringLiteral("downDy")).toInt() > 0);
  QVERIFY(result.value(QStringLiteral("jDy")).toInt() > 0);
  QVERIFY(result.value(QStringLiteral("kDy")).toInt() < 0);
  QVERIFY(result.value(QStringLiteral("docUntouchedDuringPres")).toBool());
  const auto presCalls = result.value(QStringLiteral("presCalls")).toArray();
  QCOMPARE(presCalls.size(), 2);
  QCOMPARE(presCalls.at(0).toBool(), true);
  QCOMPARE(presCalls.at(1).toBool(), false);
}

} // namespace tests

int main(int argc, char **argv) {
  QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
  QStandardPaths::setTestModeEnabled(true);
  QGuiApplication app(argc, argv);
  tests::TestMarkdownViewerJs test;
  return QTest::qExec(&test, argc, argv);
}
#include "test_markdownviewer_js.moc"
