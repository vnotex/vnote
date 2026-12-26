#include "fileoutlineextractor.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextBlock>
#include <QTextDocument>

#include <memory>
#include <string>

#include <m3/m3.h>
#include <vtextedit/asciidocdocument.h>
#include <vtextedit/vrichtexteditor.h>

#include <core/services/filetypecoreservice.h>
#include <utils/headingslugger.h>
#include <utils/markdownhtmlrenderer.h>

using namespace vnotex;

namespace {

bool isWhitespaceOnly(const QByteArray &p_data) {
  for (const char c : p_data) {
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
      return false;
    }
  }
  return true;
}

QVector<FileOutlineItem> extractMarkdownOutline(const QByteArray &p_utf8, QString *p_error) {
  if (p_utf8.isEmpty()) {
    return {};
  }
  const auto rendered =
      MarkdownHtmlRenderer::render(p_utf8, MarkdownHtmlOptions{}, {}, /*p_emitHtml=*/false);
  if (!rendered.error.isEmpty()) {
    if (p_error) {
      *p_error = rendered.error;
    }
    return {};
  }

  QVector<FileOutlineItem> items;
  items.reserve(rendered.headings.size());
  for (const auto &heading : rendered.headings) {
    if (heading.anchor.isEmpty()) {
      continue;
    }
    FileOutlineItem item;
    item.title = heading.title;
    item.anchor = heading.anchor;
    item.level = qMax(1, heading.level);
    items.append(std::move(item));
  }
  return items;
}

QVector<FileOutlineItem> extractAsciiDocOutline(const QByteArray &p_utf8, QString *p_error) {
  if (p_utf8.isEmpty()) {
    return {};
  }
  const auto document = vte::AsciiDocDocument::parse(QString::fromUtf8(p_utf8));
  // Raw heading IDs omit the title and may collide. Use the viewer's effective fragments.
  const auto ids = document ? document->effectiveHeadingIds() : QStringList{};
  if (!document || ids.size() != document->headings().size()) {
    if (p_error) {
      *p_error = QCoreApplication::translate("FileOutlineExtractor",
                                             "Failed to extract AsciiDoc headings.");
    }
    return {};
  }

  const auto &headings = document->headings();
  const int offset = !headings.isEmpty() && headings.first().m_documentTitle ? 1 : 0;
  QVector<FileOutlineItem> items;
  items.reserve(headings.size());
  for (qsizetype i = 0; i < headings.size(); ++i) {
    const auto &heading = headings.at(i);
    items.append({heading.m_title, ids.at(i), qMax(1, heading.m_level + offset)});
  }
  return items;
}

QVector<FileOutlineItem> extractMindMapOutline(const QByteArray &p_utf8, QString *p_error) {
  if (p_utf8.isEmpty() || isWhitespaceOnly(p_utf8)) {
    return {};
  }
  if (p_utf8.contains('\0')) {
    if (p_error) {
      *p_error = QStringLiteral("MindMap document contains NUL bytes.");
    }
    return {};
  }

  const std::string input(p_utf8.constData(), static_cast<size_t>(p_utf8.size()));
  M3Mindmap *rawMap = nullptr;
  if (m3_mindmap_from_json(input.c_str(), &rawMap) != M3_OK || !rawMap) {
    if (p_error) {
      *p_error = QStringLiteral("Failed to parse MindMap document.");
    }
    return {};
  }
  const std::unique_ptr<M3Mindmap, decltype(&m3_mindmap_destroy)> mapOwner(rawMap,
                                                                           m3_mindmap_destroy);

  char *rawOutline = nullptr;
  if (m3_mindmap_get_outline_json(rawMap, &rawOutline) != M3_OK || !rawOutline) {
    if (p_error) {
      *p_error = QStringLiteral("Failed to extract MindMap outline.");
    }
    return {};
  }
  const std::unique_ptr<char, decltype(&m3_string_free)> outlineOwner(rawOutline, m3_string_free);

  QJsonParseError parseError;
  const auto doc = QJsonDocument::fromJson(QByteArray(rawOutline), &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    if (p_error) {
      *p_error = QStringLiteral("Invalid MindMap outline JSON.");
    }
    return {};
  }

  struct Frame {
    QJsonObject obj;
    int level = 1;
  };

  const QJsonObject rootObj = doc.object();
  QVector<Frame> stack;
  // Push orphans in reverse order first so they follow the main tree in preorder.
  const QJsonArray orphans = rootObj.value(QStringLiteral("orphans")).toArray();
  for (int i = orphans.size() - 1; i >= 0; --i) {
    if (orphans.at(i).isObject()) {
      stack.append({orphans.at(i).toObject(), 1});
    }
  }
  stack.append({rootObj, 1});

  QVector<FileOutlineItem> items;
  while (!stack.isEmpty()) {
    const Frame current = stack.takeLast();
    const QString id = current.obj.value(QStringLiteral("id")).toString();
    const QString topic = current.obj.value(QStringLiteral("topic")).toString();
    if (!id.isEmpty()) {
      FileOutlineItem item;
      item.title = topic.isEmpty() ? QStringLiteral("(untitled)") : topic;
      item.anchor = id;
      item.level = qMax(1, current.level);
      items.append(std::move(item));
    }

    const QJsonArray children = current.obj.value(QStringLiteral("children")).toArray();
    for (int i = children.size() - 1; i >= 0; --i) {
      if (children.at(i).isObject()) {
        stack.append({children.at(i).toObject(), current.level + 1});
      }
    }
  }
  return items;
}

QVector<FileOutlineItem> extractRichTextOutline(const QByteArray &p_utf8, QString *p_error) {
  if (p_utf8.isEmpty() || isWhitespaceOnly(p_utf8)) {
    return {};
  }
  if (p_utf8.contains('\0')) {
    if (p_error) {
      *p_error = QCoreApplication::translate("FileOutlineExtractor",
                                             "Rich Text document contains NUL bytes.");
    }
    return {};
  }
  if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
    if (p_error) {
      *p_error = QCoreApplication::translate(
          "FileOutlineExtractor", "Rich Text outline extraction requires a GUI application.");
    }
    return {};
  }

  const auto document = vte::VRichTextEditor::documentFromHtml(QString::fromUtf8(p_utf8));
  if (!document) {
    if (p_error) {
      *p_error = QCoreApplication::translate("FileOutlineExtractor",
                                             "Failed to extract Rich Text headings.");
    }
    return {};
  }

  QVector<FileOutlineItem> items;
  HeadingSlugger slugger;
  for (QTextBlock b = document->firstBlock(); b.isValid(); b = b.next()) {
    const QTextBlockFormat bfmt = b.blockFormat();
    if (vte::VRichTextEditor::isCodeBlockFormat(bfmt)) {
      continue;
    }
    const int level = bfmt.headingLevel();
    if (level < 1 || level > 6) {
      continue;
    }
    QString name = b.text();
    name.replace(QChar::LineSeparator, QLatin1Char(' '));
    name = name.trimmed();
    const QString slug = name.isEmpty() ? QString() : slugger.slug(name);
    const QString anchor = slug.isEmpty() ? name : slug;
    if (anchor.isEmpty()) {
      continue;
    }
    FileOutlineItem item;
    item.title = name;
    item.anchor = anchor;
    item.level = level;
    items.append(std::move(item));
  }
  return items;
}

} // namespace

FileOutlineExtractor::Format FileOutlineExtractor::formatFromTypeName(const QString &p_typeName) {
  if (p_typeName.compare(QStringLiteral("Markdown"), Qt::CaseInsensitive) == 0) {
    return Format::Markdown;
  }
  if (p_typeName.compare(QStringLiteral("AsciiDoc"), Qt::CaseInsensitive) == 0) {
    return Format::AsciiDoc;
  }
  if (p_typeName.compare(QStringLiteral("MindMap"), Qt::CaseInsensitive) == 0) {
    return Format::MindMap;
  }
  if (p_typeName.compare(QStringLiteral("Typst"), Qt::CaseInsensitive) == 0) {
    return Format::Typst;
  }
  if (p_typeName.compare(QStringLiteral("RichText"), Qt::CaseInsensitive) == 0) {
    return Format::RichText;
  }
  return Format::Unsupported;
}

FileOutlineExtractor::Format
FileOutlineExtractor::detectFormat(const QString &p_filePath,
                                   const FileTypeCoreService *p_fileTypeSvc,
                                   const QString &p_editorType) {
  if (!p_editorType.isEmpty()) {
    const Format fromEditor = formatFromTypeName(p_editorType);
    if (fromEditor != Format::Unsupported) {
      return fromEditor;
    }
  }

  if (p_filePath.isEmpty()) {
    return Format::Unsupported;
  }

  if (p_fileTypeSvc) {
    const FileType ft = p_fileTypeSvc->getFileType(p_filePath);
    return formatFromTypeName(ft.m_typeName);
  }

  const QString suffix = QFileInfo(p_filePath).suffix().toLower();
  if (suffix == QLatin1String("md") || suffix == QLatin1String("mkd") ||
      suffix == QLatin1String("rmd") || suffix == QLatin1String("markdown")) {
    return Format::Markdown;
  }
  if (suffix == QLatin1String("adoc") || suffix == QLatin1String("asciidoc") ||
      suffix == QLatin1String("asc")) {
    return Format::AsciiDoc;
  }
  if (suffix == QLatin1String("mmm") || suffix == QLatin1String("emind") ||
      suffix == QLatin1String("vmm")) {
    return Format::MindMap;
  }
  if (suffix == QLatin1String("typ") || suffix == QLatin1String("typst")) {
    return Format::Typst;
  }
  if (suffix == QLatin1String("vhtml")) {
    return Format::RichText;
  }
  return Format::Unsupported;
}

QVector<FileOutlineItem> FileOutlineExtractor::extractFromBytes(Format p_format,
                                                                const QByteArray &p_utf8,
                                                                QString *p_error) {
  if (p_error) {
    p_error->clear();
  }
  if (p_utf8.size() > kMaxFileSizeBytes) {
    if (p_error) {
      *p_error = QStringLiteral("File exceeds the 16 MiB outline limit.");
    }
    return {};
  }

  switch (p_format) {
  case Format::Markdown:
    return extractMarkdownOutline(p_utf8, p_error);
  case Format::AsciiDoc:
    return extractAsciiDocOutline(p_utf8, p_error);
  case Format::MindMap:
    return extractMindMapOutline(p_utf8, p_error);
  case Format::RichText:
    return extractRichTextOutline(p_utf8, p_error);
  case Format::Typst:
  case Format::Unsupported:
  default:
    return {};
  }
}

QVector<FileOutlineItem> FileOutlineExtractor::extractFromFile(const QString &p_filePath,
                                                               Format p_format, QString *p_error) {
  if (p_error) {
    p_error->clear();
  }
  if (p_format != Format::Markdown && p_format != Format::MindMap && p_format != Format::AsciiDoc &&
      p_format != Format::RichText) {
    return {};
  }
  const QFileInfo fi(p_filePath);
  if (!fi.exists() || !fi.isFile()) {
    if (p_error) {
      *p_error = QStringLiteral("File does not exist.");
    }
    return {};
  }
  if (fi.size() > kMaxFileSizeBytes) {
    if (p_error) {
      *p_error = QStringLiteral("File exceeds the 16 MiB outline limit.");
    }
    return {};
  }
  QFile file(p_filePath);
  if (!file.open(QIODevice::ReadOnly)) {
    if (p_error) {
      *p_error = QStringLiteral("Failed to open file.");
    }
    return {};
  }
  const QByteArray bytes = file.read(kMaxFileSizeBytes + 1);
  if (bytes.size() > kMaxFileSizeBytes) {
    if (p_error) {
      *p_error = QStringLiteral("File exceeds the 16 MiB outline limit.");
    }
    return {};
  }
  return extractFromBytes(p_format, bytes, p_error);
}
