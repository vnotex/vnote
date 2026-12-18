#ifndef VNOTEX_RICHTEXTEDITORCONFIG_H
#define VNOTEX_RICHTEXTEDITORCONFIG_H

#include "iconfig.h"

namespace vnotex {
class MainConfig;
class IConfigMgr;

class RichTextEditorConfig : public IConfig {
public:
  enum class CenterCursor { NeverCenter, AlwaysCenter, CenterOnBottom };

  enum class WrapMode { NoWrap, WordWrap, WrapAnywhere, WordWrapOrAnywhere };

  RichTextEditorConfig(IConfigMgr *p_mgr, IConfig *p_topConfig);

  void fromJson(const QJsonObject &p_jobj) override;

  QJsonObject toJson() const override;

  CenterCursor getCenterCursor() const;
  void setCenterCursor(CenterCursor p_centerCursor);

  WrapMode getWrapMode() const;
  void setWrapMode(WrapMode p_mode);

  int getTabStopWidth() const;
  void setTabStopWidth(int p_width);

  qreal getLineSpacing() const;
  void setLineSpacing(qreal p_spacing);

  bool getConstrainImageWidthToViewport() const;
  void setConstrainImageWidthToViewport(bool p_enabled);

  int getMaxImageWidth() const;
  void setMaxImageWidth(int p_width);

  bool getCodeBlockLanguageSelectorEnabled() const;
  void setCodeBlockLanguageSelectorEnabled(bool p_enabled);

  bool getCodeBlockLineWrapEnabled() const;
  void setCodeBlockLineWrapEnabled(bool p_enabled);

  bool getHighlightCursorLine() const;
  void setHighlightCursorLine(bool p_enabled);

  bool getAutoSectionNumberEnabled() const;
  void setAutoSectionNumberEnabled(bool p_enabled);

private:
  friend class MainConfig;

  static QString centerCursorToString(CenterCursor p_cursor);
  static CenterCursor stringToCenterCursor(const QString &p_str);

  static QString wrapModeToString(WrapMode p_mode);
  static WrapMode stringToWrapMode(const QString &p_str);

  static int normalizeTabStopWidth(int p_width);
  static qreal normalizeLineSpacing(qreal p_spacing);
  static int normalizeMaxImageWidth(int p_width);

  CenterCursor m_centerCursor = CenterCursor::NeverCenter;

  WrapMode m_wrapMode = WrapMode::WordWrap;

  int m_tabStopWidth = 4;

  qreal m_lineSpacing = 1.0;

  bool m_constrainImageWidthToViewport = true;

  int m_maxImageWidth = 0;

  bool m_codeBlockLanguageSelectorEnabled = true;

  bool m_codeBlockLineWrapEnabled = false;

  bool m_highlightCursorLine = false;

  bool m_autoSectionNumberEnabled = false;
};
} // namespace vnotex

#endif // VNOTEX_RICHTEXTEDITORCONFIG_H
