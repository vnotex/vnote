#include "mainconfig.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeySequence>
#include <QVersionNumber>

#include <algorithm>

#include "coreconfig.h"
#include "editorconfig.h"
#include "iconfigmgr.h"
#include "markdowneditorconfig.h"
#include "mindmapeditorconfig.h"
#include "pdfviewerconfig.h"
#include "texteditorconfig.h"
#include "widgetconfig.h"

using namespace vnotex;

namespace {
bool containsCtrlAlt(const QString &p_shortcut) {
  const QKeySequence keys(p_shortcut, QKeySequence::PortableText);
  for (int i = 0; i < keys.count(); ++i) {
    const auto modifiers = keys[i].keyboardModifiers();
    if (modifiers.testFlag(Qt::ControlModifier) && modifiers.testFlag(Qt::AltModifier)) {
      return true;
    }
  }
  return false;
}
} // namespace

MainConfig::MainConfig(IConfigMgr *p_mgr) : IConfig(p_mgr, nullptr) {
  m_childConfigs.resize(ChildConfigIndex::ChildConfigCount);
  m_childConfigs[ChildConfigIndex::CoreConfigIndex].reset(new CoreConfig(p_mgr, this));
  m_childConfigs[ChildConfigIndex::EditorConfigIndex].reset(new EditorConfig(p_mgr, this));
  m_childConfigs[ChildConfigIndex::WidgetConfigIndex].reset(new WidgetConfig(p_mgr, this));
}

MainConfig::~MainConfig() {}

void MainConfig::fromJson(const QJsonObject &p_jobj) {
  // p_jobj MUST already be merged (defaults + user overrides). ConfigMgr2::init() guarantees
  // this by applying the user's document as an RFC 7386 merge patch on top of the defaults;
  // most children map an absent key to false/0/"", so raw input would wipe defaults.
  loadMetadata(p_jobj);

  for (auto &childConfig : m_childConfigs) {
    Q_ASSERT(childConfig);
    childConfig->fromJson(p_jobj.value(childConfig->getSectionName()).toObject());
  }

  auto &coreConfig = getCoreConfig();
  if (!coreConfig.isCtrlAltShortcutsAllowed()) {
    // Filter the loaded runtime view, never the bindings serialized by toJson().
    auto filter = [](QStringList &p_shortcuts) {
      for (auto &shortcut : p_shortcuts) {
        if (containsCtrlAlt(shortcut)) {
          shortcut.clear();
        }
      }
    };
    filter(coreConfig.m_effectiveShortcuts);
    filter(getEditorConfig().m_effectiveShortcuts);
    coreConfig.m_shortcutLeaderKeyFiltered = containsCtrlAlt(coreConfig.m_shortcutLeaderKey);

    auto &mindMapConfig = getEditorConfig().getMindMapEditorConfig();
    for (auto it = mindMapConfig.m_effectiveShortcuts.begin();
         it != mindMapConfig.m_effectiveShortcuts.end(); ++it) {
      if (!it.value().isArray()) {
        continue;
      }
      auto bindings = it.value().toArray();
      for (int i = bindings.size() - 1; i >= 0; --i) {
        if (bindings.at(i).isString() && containsCtrlAlt(bindings.at(i).toString())) {
          bindings.removeAt(i);
        }
      }
      it.value() = bindings;
    }
  }
}

void MainConfig::loadMetadata(const QJsonObject &p_jobj) {
  // Extract metadata from merged JSON
  const auto metaObj = p_jobj.value(QStringLiteral("metadata")).toObject();

  m_version = metaObj.value(QStringLiteral("version")).toString();
}

QJsonObject MainConfig::saveMetaData() const {
  QJsonObject metaObj;
  metaObj[QStringLiteral("version")] = m_version;
  return metaObj;
}

CoreConfig &MainConfig::getCoreConfig() {
  return *static_cast<CoreConfig *>(m_childConfigs[ChildConfigIndex::CoreConfigIndex].data());
}

EditorConfig &MainConfig::getEditorConfig() {
  return *static_cast<EditorConfig *>(m_childConfigs[ChildConfigIndex::EditorConfigIndex].data());
}

WidgetConfig &MainConfig::getWidgetConfig() {
  return *static_cast<WidgetConfig *>(m_childConfigs[ChildConfigIndex::WidgetConfigIndex].data());
}

void MainConfig::update() { getMgr()->updateMainConfig(toJson()); }

QJsonObject MainConfig::toJson() const {
  QJsonObject obj;
  obj[QStringLiteral("metadata")] = saveMetaData();
  for (const auto &childConfig : m_childConfigs) {
    Q_ASSERT(childConfig);
    obj[childConfig->getSectionName()] = childConfig->toJson();
  }
  return obj;
}

void MainConfig::doVersionSpecificOverride(const QString &p_previousVersion) {
  // In a new version, we may want to change one value by force so that a stale
  // user override no longer masks a new default. Each override MUST be gated on
  // the version it was introduced in, so it runs only once for the relevant
  // upgrade and never destroys config on downgrade or later upgrades.

  // 4.4.4: the interactive table in-place preview became a default source. An
  // existing installation has "inplacePreviewSources" already persisted without
  // it (fromJson rebuilds the flags purely from that string), so the new C++
  // default would only ever reach a fresh start. Add the flag once, without
  // touching the other sources the user may have turned off.
  //
  // A user who turned OFF every source is left alone: that empty set is a
  // blanket opt-out from in-place preview, and this preview can rewrite the
  // Markdown source, so it must not become their only enabled source.
  //
  // Known limitation: a 4.4.4+ -> 4.4.3 downgrade stamps the version back down
  // (older builds have no notion of a newer config), so a later re-upgrade runs
  // this override a second time and re-enables Table for a user who had turned
  // it off. Undoing that would need a migration marker outside the config JSON,
  // which is not worth it for a single checkbox.
  // Gated on the previous version only, not on ConfigMgr2::c_version: the flag
  // exists from this build onward, so a config written by any older build should
  // pick it up at the first version change, whichever release that turns out to
  // be.
  static const QVersionNumber c_tableSourceVersion(4, 4, 4);
  if (QVersionNumber::fromString(p_previousVersion) < c_tableSourceVersion) {
    auto &mdConfig = getEditorConfig().getMarkdownEditorConfig();
    const auto srcs = mdConfig.getInplacePreviewSources();
    if (srcs != MarkdownEditorConfig::InplacePreviewSources(
                    MarkdownEditorConfig::InplacePreviewSource::NoInplacePreview)) {
      mdConfig.setInplacePreviewSources(srcs | MarkdownEditorConfig::InplacePreviewSource::Table);
    }
  }

  // 4.6.0: pdf.js was upgraded from v3.11.174 to v6.2.108. The bundle is ESM-only,
  // so `build/pdf.js` / `web/viewer.js` / `pdfviewer.js` no longer exist and are
  // replaced by `build/pdf.mjs` / `web/viewer.mjs` / `pdfviewer.mjs`.
  //
  // This override is MANDATORY, not cosmetic. `editor.pdf_viewer.viewerResource` is
  // persisted verbatim for every existing user, and WebResource::init() takes the
  // persisted object WHOLESALE (it even resizes the resource vector from the JSON),
  // so there is no app-vs-user merge that could heal it. Without the reset, every
  // upgrading user's PDF viewer would silently load three files that are not on
  // disk and render a blank page.
  //
  // Same known limitation as the 4.4.4 override above: a downgrade stamps the
  // version back down, so a later re-upgrade re-runs this and discards any manual
  // customization of the script list a second time. That is the correct trade —
  // a stale list here is a non-functional viewer, not a checkbox.
  static const QVersionNumber c_pdfJsV6Version(4, 6, 0);
  if (QVersionNumber::fromString(p_previousVersion) < c_pdfJsV6Version) {
    auto &pdfConfig = getEditorConfig().getPdfViewerConfig();
    pdfConfig.m_viewerResource = PdfViewerConfig::defaultViewerResource();
  }

  // Profiles through 4.14.0 keep their saved alias array instead of new defaults.
  // Include 4.14.0 when its next version change reaches this hook. Preserve custom
  // definitions and a blanket opt-out; individual deletions cannot be distinguished
  // from aliases that an older release never supplied.
  static const QVersionNumber c_unitedEntryAliasesVersion(4, 14, 1);
  if (QVersionNumber::fromString(p_previousVersion) < c_unitedEntryAliasesVersion) {
    auto &coreConfig = getCoreConfig();
    auto aliases = coreConfig.getUnitedEntryAlias();
    if (!aliases.isEmpty()) {
      for (const auto &alias : CoreConfig::defaultUnitedEntryAliases()) {
        const auto name = alias.toObject().value(QStringLiteral("name")).toString();
        const bool exists = std::any_of(
            aliases.constBegin(), aliases.constEnd(), [&name](const QJsonValue &p_alias) {
              return p_alias.toObject().value(QStringLiteral("name")).toString() == name;
            });
        if (!exists) {
          aliases.append(alias);
        }
      }
      coreConfig.setUnitedEntryAlias(aliases);
    }
  }

  // Include profiles stamped 4.15.0 on their next version change. Saved Read
  // cannot be distinguished from the old default; preserve choices from 4.15.1 on.
  static const QVersionNumber c_defaultEditModeVersion(4, 15, 1);
  if (QVersionNumber::fromString(p_previousVersion) < c_defaultEditModeVersion) {
    getCoreConfig().setDefaultOpenMode(ViewWindowMode::Edit);
  }

  // Supply descriptions omitted by legacy defaults without replacing custom aliases
  // or explicit descriptions (including an empty description).
  static const QVersionNumber c_unitedEntryDescriptionsVersion(4, 15, 3);
  if (QVersionNumber::fromString(p_previousVersion) < c_unitedEntryDescriptionsVersion) {
    auto &coreConfig = getCoreConfig();
    auto aliases = coreConfig.getUnitedEntryAlias();
    const auto &defaults = CoreConfig::defaultUnitedEntryAliases();
    for (qsizetype i = 0; i < aliases.size(); ++i) {
      auto alias = aliases.at(i).toObject();
      if (alias.contains(QStringLiteral("description"))) {
        continue;
      }
      for (const auto &defaultValue : defaults) {
        const auto defaultAlias = defaultValue.toObject();
        if (alias.value(QStringLiteral("name")) == defaultAlias.value(QStringLiteral("name")) &&
            alias.value(QStringLiteral("value")) == defaultAlias.value(QStringLiteral("value"))) {
          alias.insert(QStringLiteral("description"),
                       defaultAlias.value(QStringLiteral("description")));
          aliases[i] = alias;
          break;
        }
      }
    }
    coreConfig.setUnitedEntryAlias(aliases);
  }

  static const QVersionNumber c_nativeSyntaxVersion(4, 15, 3);
  if (QVersionNumber::fromString(p_previousVersion) < c_nativeSyntaxVersion) {
    auto migrate = [](WebResource &p_resource) {
      for (auto &group : p_resource.m_resources) {
        if (group.m_name != QStringLiteral("prism")) {
          continue;
        }
        group.m_name = QStringLiteral("codehighlight");
        // Keep this group at the same index with exactly its existing enabled state.
        // A custom-only or empty group stays custom-only/empty; absence is an opt-out.
        bool replaced = group.m_scripts.contains(QStringLiteral("web/js/codeblockhighlighter.js"));
        for (auto it = group.m_scripts.begin(); it != group.m_scripts.end();) {
          if (*it == QStringLiteral("web/js/prism.js") ||
              *it == QStringLiteral("web/js/prism/prism.min.js")) {
            if (!replaced) {
              *it++ = QStringLiteral("web/js/codeblockhighlighter.js");
              replaced = true;
            } else {
              it = group.m_scripts.erase(it);
            }
          } else {
            ++it;
          }
        }
        static const QStringList bundledThemes = {
            QStringLiteral("dreamy"),         QStringLiteral("everforest-dark"),
            QStringLiteral("jadeite"),        QStringLiteral("latex-dark"),
            QStringLiteral("latex-light"),    QStringLiteral("lucius"),
            QStringLiteral("moonlight"),      QStringLiteral("native"),
            QStringLiteral("pink-shock"),     QStringLiteral("pure"),
            QStringLiteral("solarized-dark"), QStringLiteral("solarized-light"),
            QStringLiteral("vscode-dark"),    QStringLiteral("vue-dark"),
            QStringLiteral("vue-light"),      QStringLiteral("vx-idea")};
        for (const auto &theme : bundledThemes) {
          group.m_styles.removeAll(QStringLiteral("themes/%1/highlight.css").arg(theme));
        }
        group.m_styles.removeAll(
            QStringLiteral("themes/vx-idea/code_highlight/highlight-dark.css"));
        group.m_styles.removeAll(
            QStringLiteral("themes/vx-idea/code_highlight/highlight-one-light.css"));
      }
    };
    auto &markdown = getEditorConfig().getMarkdownEditorConfig();
    migrate(markdown.m_viewerResource);
    migrate(markdown.m_exportResource);
  }

  // Supply list_all omitted by legacy defaults without replacing custom aliases
  // or explicit list_all settings (including an explicit false opt-out).
  static const QVersionNumber c_unitedEntryListAllVersion(4, 18, 1);
  if (QVersionNumber::fromString(p_previousVersion) < c_unitedEntryListAllVersion) {
    auto &coreConfig = getCoreConfig();
    auto aliases = coreConfig.getUnitedEntryAlias();
    const auto &defaults = CoreConfig::defaultUnitedEntryAliases();
    for (qsizetype i = 0; i < aliases.size(); ++i) {
      auto alias = aliases.at(i).toObject();
      if (alias.contains(QStringLiteral("list_all"))) {
        continue;
      }
      for (const auto &defaultValue : defaults) {
        const auto defaultAlias = defaultValue.toObject();
        if (alias.value(QStringLiteral("name")) == defaultAlias.value(QStringLiteral("name")) &&
            alias.value(QStringLiteral("value")) == defaultAlias.value(QStringLiteral("value"))) {
          alias.insert(QStringLiteral("list_all"), defaultAlias.value(QStringLiteral("list_all")));
          aliases[i] = alias;
          break;
        }
      }
    }
    coreConfig.setUnitedEntryAlias(aliases);
  }

  // Migrate legacy default theme "pure" to "aurora-light" for profiles below
  // 4.21.1. Non-"pure" themes are preserved; profiles stamped 4.21.1+ keep
  // explicit "pure" choices.
  static const QVersionNumber c_defaultThemeVersion(4, 21, 1);
  if (QVersionNumber::fromString(p_previousVersion) < c_defaultThemeVersion) {
    auto &coreConfig = getCoreConfig();
    if (coreConfig.getTheme() == QStringLiteral("pure")) {
      coreConfig.setTheme(QStringLiteral("aurora-light"));
    }
  }
}

QString MainConfig::peekVersion(const QJsonObject &p_jboj) {
  const auto metaObj = p_jboj.value(QStringLiteral("metadata")).toObject();
  return metaObj.value(QStringLiteral("version")).toString();
}
