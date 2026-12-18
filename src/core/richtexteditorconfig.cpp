#include "richtexteditorconfig.h"

#include <cmath>

using namespace vnotex;

RichTextEditorConfig::RichTextEditorConfig(IConfigMgr *p_mgr, IConfig *p_topConfig)
    : IConfig(p_mgr, p_topConfig) {
  m_sectionName = QStringLiteral("richTextEditor");
}

void RichTextEditorConfig::fromJson(const QJsonObject &p_jobj) {
  m_centerCursor = stringToCenterCursor(p_jobj.value(QStringLiteral("centerCursor")).toString());

  m_wrapMode = stringToWrapMode(p_jobj.value(QStringLiteral("wrapMode")).toString());

  {
    const auto val = p_jobj.value(QStringLiteral("tabStopWidth"));
    m_tabStopWidth = val.isDouble() ? normalizeTabStopWidth(val.toInt(4)) : 4;
  }

  {
    const auto val = p_jobj.value(QStringLiteral("lineSpacing"));
    m_lineSpacing = val.isDouble() ? normalizeLineSpacing(val.toDouble(1.0)) : 1.0;
  }

  {
    const auto val = p_jobj.value(QStringLiteral("constrainImageWidthToViewport"));
    m_constrainImageWidthToViewport = val.isBool() ? val.toBool() : true;
  }

  {
    const auto val = p_jobj.value(QStringLiteral("maxImageWidth"));
    m_maxImageWidth = val.isDouble() ? normalizeMaxImageWidth(val.toInt(0)) : 0;
  }

  {
    const auto val = p_jobj.value(QStringLiteral("codeBlockLanguageSelectorEnabled"));
    m_codeBlockLanguageSelectorEnabled = val.isBool() ? val.toBool() : true;
  }

  {
    const auto val = p_jobj.value(QStringLiteral("codeBlockLineWrapEnabled"));
    m_codeBlockLineWrapEnabled = val.isBool() ? val.toBool() : false;
  }

  {
    const auto val = p_jobj.value(QStringLiteral("highlightCursorLine"));
    m_highlightCursorLine = val.isBool() ? val.toBool() : false;
  }

  m_autoSectionNumberEnabled = p_jobj.value(QStringLiteral("autoSectionNumber")).toBool();
}

QJsonObject RichTextEditorConfig::toJson() const {
  QJsonObject obj;
  obj[QStringLiteral("centerCursor")] = centerCursorToString(m_centerCursor);
  obj[QStringLiteral("wrapMode")] = wrapModeToString(m_wrapMode);
  obj[QStringLiteral("tabStopWidth")] = m_tabStopWidth;
  obj[QStringLiteral("lineSpacing")] = m_lineSpacing;
  obj[QStringLiteral("constrainImageWidthToViewport")] = m_constrainImageWidthToViewport;
  obj[QStringLiteral("codeBlockLineWrapEnabled")] = m_codeBlockLineWrapEnabled;
  obj[QStringLiteral("maxImageWidth")] = m_maxImageWidth;
  obj[QStringLiteral("codeBlockLanguageSelectorEnabled")] = m_codeBlockLanguageSelectorEnabled;
  obj[QStringLiteral("highlightCursorLine")] = m_highlightCursorLine;
  obj[QStringLiteral("autoSectionNumber")] = m_autoSectionNumberEnabled;
  return obj;
}

QString RichTextEditorConfig::centerCursorToString(CenterCursor p_cursor) {
  switch (p_cursor) {
  case CenterCursor::AlwaysCenter:
    return QStringLiteral("always");

  case CenterCursor::CenterOnBottom:
    return QStringLiteral("bottom");

  default:
    return QStringLiteral("never");
  }
}

RichTextEditorConfig::CenterCursor
RichTextEditorConfig::stringToCenterCursor(const QString &p_str) {
  const auto centerCursor = p_str.toLower();
  if (centerCursor == QStringLiteral("always")) {
    return CenterCursor::AlwaysCenter;
  } else if (centerCursor == QStringLiteral("bottom")) {
    return CenterCursor::CenterOnBottom;
  } else {
    return CenterCursor::NeverCenter;
  }
}

QString RichTextEditorConfig::wrapModeToString(WrapMode p_mode) {
  switch (p_mode) {
  case WrapMode::NoWrap:
    return QStringLiteral("none");

  case WrapMode::WrapAnywhere:
    return QStringLiteral("anywhere");

  case WrapMode::WordWrapOrAnywhere:
    return QStringLiteral("word_anywhere");

  default:
    return QStringLiteral("word");
  }
}

RichTextEditorConfig::WrapMode RichTextEditorConfig::stringToWrapMode(const QString &p_str) {
  const auto wrapMode = p_str.toLower();
  if (wrapMode == QStringLiteral("none")) {
    return WrapMode::NoWrap;
  } else if (wrapMode == QStringLiteral("anywhere")) {
    return WrapMode::WrapAnywhere;
  } else if (wrapMode == QStringLiteral("word_anywhere")) {
    return WrapMode::WordWrapOrAnywhere;
  } else {
    return WrapMode::WordWrap;
  }
}

int RichTextEditorConfig::normalizeTabStopWidth(int p_width) { return qBound(1, p_width, 32); }

qreal RichTextEditorConfig::normalizeLineSpacing(qreal p_spacing) {
  if (!std::isfinite(p_spacing)) {
    return 1.0;
  }
  const qreal clamped = qBound(1.0, p_spacing, 5.0);
  return std::round(clamped * 100.0) / 100.0;
}

int RichTextEditorConfig::normalizeMaxImageWidth(int p_width) { return qMax(0, p_width); }

RichTextEditorConfig::CenterCursor RichTextEditorConfig::getCenterCursor() const {
  return m_centerCursor;
}

void RichTextEditorConfig::setCenterCursor(CenterCursor p_centerCursor) {
  updateConfig(m_centerCursor, p_centerCursor, this);
}

RichTextEditorConfig::WrapMode RichTextEditorConfig::getWrapMode() const { return m_wrapMode; }

void RichTextEditorConfig::setWrapMode(WrapMode p_mode) { updateConfig(m_wrapMode, p_mode, this); }

int RichTextEditorConfig::getTabStopWidth() const { return m_tabStopWidth; }

void RichTextEditorConfig::setTabStopWidth(int p_width) {
  updateConfig(m_tabStopWidth, normalizeTabStopWidth(p_width), this);
}

qreal RichTextEditorConfig::getLineSpacing() const { return m_lineSpacing; }

void RichTextEditorConfig::setLineSpacing(qreal p_spacing) {
  updateConfig(m_lineSpacing, normalizeLineSpacing(p_spacing), this);
}

bool RichTextEditorConfig::getConstrainImageWidthToViewport() const {
  return m_constrainImageWidthToViewport;
}

void RichTextEditorConfig::setConstrainImageWidthToViewport(bool p_enabled) {
  updateConfig(m_constrainImageWidthToViewport, p_enabled, this);
}

int RichTextEditorConfig::getMaxImageWidth() const { return m_maxImageWidth; }

void RichTextEditorConfig::setMaxImageWidth(int p_width) {
  updateConfig(m_maxImageWidth, normalizeMaxImageWidth(p_width), this);
}

bool RichTextEditorConfig::getCodeBlockLanguageSelectorEnabled() const {
  return m_codeBlockLanguageSelectorEnabled;
}

void RichTextEditorConfig::setCodeBlockLanguageSelectorEnabled(bool p_enabled) {
  updateConfig(m_codeBlockLanguageSelectorEnabled, p_enabled, this);
}

bool RichTextEditorConfig::getCodeBlockLineWrapEnabled() const {
  return m_codeBlockLineWrapEnabled;
}

void RichTextEditorConfig::setCodeBlockLineWrapEnabled(bool p_enabled) {
  updateConfig(m_codeBlockLineWrapEnabled, p_enabled, this);
}

bool RichTextEditorConfig::getHighlightCursorLine() const { return m_highlightCursorLine; }

void RichTextEditorConfig::setHighlightCursorLine(bool p_enabled) {
  updateConfig(m_highlightCursorLine, p_enabled, this);
}

bool RichTextEditorConfig::getAutoSectionNumberEnabled() const {
  return m_autoSectionNumberEnabled;
}

void RichTextEditorConfig::setAutoSectionNumberEnabled(bool p_enabled) {
  updateConfig(m_autoSectionNumberEnabled, p_enabled, this);
}
