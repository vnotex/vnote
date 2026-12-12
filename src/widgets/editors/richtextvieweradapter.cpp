#include "richtextvieweradapter.h"

using namespace vnotex;

RichTextViewerAdapter::SelectionState
RichTextViewerAdapter::SelectionState::fromJson(const QJsonObject &p_obj) {
  SelectionState s;
  s.m_editable = p_obj.value(QStringLiteral("editable")).toBool(false);
  s.m_headingLevel = p_obj.value(QStringLiteral("headingLevel")).toInt(0);
  s.m_bold = p_obj.value(QStringLiteral("bold")).toBool(false);
  s.m_italic = p_obj.value(QStringLiteral("italic")).toBool(false);
  s.m_underline = p_obj.value(QStringLiteral("underline")).toBool(false);
  s.m_strike = p_obj.value(QStringLiteral("strike")).toBool(false);
  s.m_highlight = p_obj.value(QStringLiteral("highlight")).toBool(false);
  s.m_code = p_obj.value(QStringLiteral("code")).toBool(false);
  s.m_codeBlock = p_obj.value(QStringLiteral("codeBlock")).toBool(false);
  s.m_blockquote = p_obj.value(QStringLiteral("blockquote")).toBool(false);
  s.m_bulletList = p_obj.value(QStringLiteral("bulletList")).toBool(false);
  s.m_orderedList = p_obj.value(QStringLiteral("orderedList")).toBool(false);
  s.m_taskList = p_obj.value(QStringLiteral("taskList")).toBool(false);
  s.m_link = p_obj.value(QStringLiteral("link")).toBool(false);
  s.m_linkHref = p_obj.value(QStringLiteral("linkHref")).toString();
  s.m_selectedText = p_obj.value(QStringLiteral("selectedText")).toString();
  s.m_inTable = p_obj.value(QStringLiteral("inTable")).toBool(false);
  s.m_canMergeCells = p_obj.value(QStringLiteral("canMergeCells")).toBool(false);
  s.m_canSplitCell = p_obj.value(QStringLiteral("canSplitCell")).toBool(false);
  s.m_canAddRowBefore = p_obj.value(QStringLiteral("canAddRowBefore")).toBool(false);
  s.m_canAddRowAfter = p_obj.value(QStringLiteral("canAddRowAfter")).toBool(false);
  s.m_canDeleteRow = p_obj.value(QStringLiteral("canDeleteRow")).toBool(false);
  s.m_canAddColumnBefore = p_obj.value(QStringLiteral("canAddColumnBefore")).toBool(false);
  s.m_canAddColumnAfter = p_obj.value(QStringLiteral("canAddColumnAfter")).toBool(false);
  s.m_canDeleteColumn = p_obj.value(QStringLiteral("canDeleteColumn")).toBool(false);
  s.m_canDeleteTable = p_obj.value(QStringLiteral("canDeleteTable")).toBool(false);
  s.m_tableCellAlign = p_obj.value(QStringLiteral("tableCellAlign")).toString();
  s.m_canUndo = p_obj.value(QStringLiteral("canUndo")).toBool(false);
  s.m_canRedo = p_obj.value(QStringLiteral("canRedo")).toBool(false);
  return s;
}

RichTextViewerAdapter::RichTextViewerAdapter(QObject *p_parent) : WebViewAdapter(p_parent) {}

void RichTextViewerAdapter::loadContent(const QString &p_html, bool p_editable) {
  ++m_loadGeneration;
  const quint64 generation = m_loadGeneration;
  m_cachedHtml = p_html;
  m_dirtyRev = 0;
  m_syncedRev = 0;

  if (isReady()) {
    emit loadContentRequested(generation, p_html, p_editable);
  } else {
    pendAction([this, generation, p_html, p_editable]() {
      if (generation == m_loadGeneration) {
        emit loadContentRequested(generation, p_html, p_editable);
      }
    });
  }
}

void RichTextViewerAdapter::setEditable(bool p_editable) {
  if (isReady()) {
    emit setEditableRequested(p_editable);
  } else {
    pendAction([this, p_editable]() { emit setEditableRequested(p_editable); });
  }
}

void RichTextViewerAdapter::execCommand(const QString &p_command, const QJsonObject &p_args) {
  if (isReady()) {
    emit commandRequested(p_command, p_args);
  } else {
    pendAction([this, p_command, p_args]() { emit commandRequested(p_command, p_args); });
  }
}

void RichTextViewerAdapter::applyThemeCss(const QString &p_css) {
  if (isReady()) {
    emit themeCssRequested(p_css);
  } else {
    pendAction([this, p_css]() { emit themeCssRequested(p_css); });
  }
}

void RichTextViewerAdapter::scroll(bool p_up) {
  if (isReady()) {
    emit scrollRequested(p_up);
  } else {
    pendAction([this, p_up]() { emit scrollRequested(p_up); });
  }
}

void RichTextViewerAdapter::notifyDirty(quint64 p_generation, int p_rev) {
  if (p_generation != m_loadGeneration || p_rev <= 0) {
    return;
  }
  if (p_rev > m_dirtyRev) {
    m_dirtyRev = p_rev;
  }
  emit dirtyChanged(true);
}

void RichTextViewerAdapter::syncHtml(quint64 p_generation, int p_rev, const QString &p_html) {
  if (p_generation != m_loadGeneration || p_rev <= 0 || p_rev < m_syncedRev) {
    return;
  }
  m_cachedHtml = p_html;
  m_syncedRev = p_rev;
  if (p_rev > m_dirtyRev) {
    m_dirtyRev = p_rev;
  }
  emit contentSynced(p_rev);
}

void RichTextViewerAdapter::setSelectionState(const QJsonObject &p_state) {
  m_selectionState = SelectionState::fromJson(p_state);
  emit selectionStateChanged();
}

void RichTextViewerAdapter::requestSave() { emit saveRequested(); }

void RichTextViewerAdapter::copyHtml(const QString &p_html) { emit copyHtmlRequested(p_html); }
void RichTextViewerAdapter::openLink(const QString &p_href) { emit linkOpenRequested(p_href); }
