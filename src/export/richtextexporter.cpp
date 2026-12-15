#include "richtextexporter.h"

#include <QFileInfo>
#include <QSaveFile>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextList>
#include <QTextTable>
#include <QThread>
#include <QUrl>
#include <algorithm>
#include <utility>

#include <vtextedit/markdowntext.h>
#include <vtextedit/vrichtexteditor.h>

#include <controllers/richtextviewwindowcontroller.h>
#include <notelinkextractors.h>
#include <utils/contentmediautils.h>

using namespace vnotex;

namespace {
using Context = vte::MarkdownText::Context;
using RichText = vte::VRichTextEditor;

QString linkDestination(const QString &p_href) {
  const QUrl url(p_href.trimmed());
  if (!url.isValid() || (url.isRelative() && !url.authority().isEmpty()) ||
      (!url.isRelative() && url.scheme() != QLatin1String("https") &&
       url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("mailto") &&
       url.scheme() != QLatin1String("tel"))) {
    return {};
  }
  return url.toString(QUrl::FullyEncoded);
}

QString markdownDestination(QString p_url) {
  // CommonMark decodes entities even inside angle-delimited destinations.
  // Keep URL separators intact, including a literal entity-shaped filename.
  return QStringLiteral("](<") + p_url.replace(QLatin1Char('&'), QStringLiteral("&amp;")) +
         QStringLiteral(">)");
}

QString ticks(const QString &p_code, int p_minimum) {
  qsizetype run = 0, width = p_minimum;
  for (const auto ch : p_code) {
    run = ch == QLatin1Char('`') ? run + 1 : 0;
    width = qMax(width, run + 1);
  }
  return QString(width, QLatin1Char('`'));
}

QString inlineCode(const QString &p_code) {
  const QString delimiter = ticks(p_code, 1);
  const bool pad = p_code.startsWith(QLatin1Char('`')) || p_code.endsWith(QLatin1Char('`')) ||
                   (p_code.startsWith(QLatin1Char(' ')) && p_code.endsWith(QLatin1Char(' ')) &&
                    !p_code.trimmed().isEmpty());
  return pad ? delimiter + QLatin1Char(' ') + p_code + QLatin1Char(' ') + delimiter
             : delimiter + p_code + delimiter;
}

// Emit only typed formatting, never CSS or markup from the source document.
QString textStyle(const QTextCharFormat &p_format) {
  QString css;
  if (p_format.foreground().style() == Qt::SolidPattern) {
    css += QStringLiteral("color:%1;").arg(p_format.foreground().color().name());
  }
  if (p_format.background().style() == Qt::SolidPattern) {
    css += QStringLiteral("background-color:%1;").arg(p_format.background().color().name());
  }
  if (p_format.fontPointSize() > 0) {
    css += QStringLiteral("font-size:%1pt;").arg(p_format.fontPointSize());
  } else if (p_format.hasProperty(QTextFormat::FontPixelSize)) {
    css += QStringLiteral("font-size:%1px;").arg(p_format.intProperty(QTextFormat::FontPixelSize));
  }
  const auto family = p_format.fontFamilies().toStringList().value(0);
  if (!family.isEmpty() && std::all_of(family.cbegin(), family.cend(), [](QChar p_ch) {
        return p_ch.isLetterOrNumber() || p_ch == QLatin1Char(' ') || p_ch == QLatin1Char('-');
      })) {
    css += QStringLiteral("font-family:'%1';").arg(family);
  }
  return css;
}

QString blockStyle(const QTextBlockFormat &p_format) {
  QString css;
  if (p_format.alignment().testFlag(Qt::AlignHCenter)) {
    css = QStringLiteral("text-align:center;");
  } else if (p_format.alignment().testFlag(Qt::AlignRight)) {
    css = QStringLiteral("text-align:right;");
  } else if (p_format.alignment().testFlag(Qt::AlignJustify)) {
    css = QStringLiteral("text-align:justify;");
  }
  if (p_format.background().style() == Qt::SolidPattern) {
    css += QStringLiteral("background-color:%1;").arg(p_format.background().color().name());
  }
  return css.isEmpty() ? QString() : QStringLiteral(" style=\"%1\"").arg(css);
}

// The same walk supplies standalone HTML, print/custom HTML and Markdown.
// A complex table in Markdown uses the HTML projection, but its images still
// belong to the Markdown bundle, not an intermediate HTML directory.
class DocumentWriter {
public:
  DocumentWriter(const ExportInput &p_input, bool p_markdown, const bool &p_stopped)
      : m_input(p_input), m_markdown(p_markdown), m_stopped(p_stopped) {}

  QString write(const QTextDocument &p_document) {
    const auto *root = p_document.rootFrame();
    if (!m_markdown) {
      const auto title = p_document.metaInformation(QTextDocument::DocumentTitle);
      const auto name =
          title.isEmpty() ? QFileInfo(m_input.file.fileName).completeBaseName() : title;
      m_output = QStringLiteral("<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><title>") +
                 name.toHtmlEscaped() +
                 QStringLiteral(
                     "</title><style>body{overflow-wrap:anywhere}p,li,td,th{white-space:pre-wrap}"
                     "pre{white-space:pre-wrap}img{max-width:100%}table{border-collapse:collapse}"
                     "td,th{border:1px solid;padding:.3em}blockquote{border-left:.2em solid;"
                     "padding-left:1em}</style></head><body>\n");
    }
    writeRange(root->begin(), root->end(), m_markdown);
    if (!m_markdown) {
      m_output += QStringLiteral("</body></html>\n");
    } else if (m_output.endsWith(QLatin1String("\n\n"))) {
      m_output.chop(1);
    }
    return std::move(m_output);
  }

  QStringList m_images;
  QStringList m_warnings;
  bool m_failed = false;

private:
  QString imageSource(const QString &p_name) {
    auto it = m_sources.constFind(p_name);
    if (it != m_sources.cend()) {
      return it.value();
    }
    const bool embedded = p_name.startsWith(QLatin1String("data:image/"), Qt::CaseInsensitive);
    QString path, source;
    if (embedded) {
      source = p_name;
    } else {
      const QUrl url(p_name);
      if (url.isValid() && url.isRelative() && url.authority().isEmpty()) {
        path = url.path(QUrl::FullyDecoded);
        source = ContentMediaUtils::resolveRelativeImageFile(path, m_input.file.resourcePath);
      }
    }
    QString resolved;
    QByteArray bytes, format;
    // Never submit an authored URL to the controller's network/file reader.
    if (!source.isEmpty() && RichTextViewWindowController::readImageData(source, bytes, &format)) {
      if (m_markdown && !embedded) {
        m_images.append(path);
        // A bundle names an actual file. Retain encoded filename characters,
        // but not query/fragment components that were not part of the copy.
        QUrl local;
        local.setPath(path, QUrl::DecodedMode);
        resolved = local.toString(QUrl::FullyEncoded);
      } else {
        resolved = QStringLiteral("data:image/") + QString::fromLatin1(format) +
                   QStringLiteral(";base64,") + QString::fromLatin1(bytes.toBase64());
      }
    } else {
      m_warnings.append(RichTextExporter::tr("Skipped an unavailable or unsupported image in %1.")
                            .arg(m_input.file.fileName));
    }
    m_sources.insert(p_name, resolved);
    return resolved;
  }

  QString literal(const QString &p_text, Context p_context) {
    auto result = vte::MarkdownText::toMarkdown(p_text, p_context);
    if (result.isNull()) {
      m_failed = true;
    }
    return result;
  }

  QString image(const QTextImageFormat &p_image, bool p_md) {
    const auto src = imageSource(p_image.name());
    auto alt = p_image.stringProperty(QTextFormat::ImageAltText);
    if (p_md) {
      alt.replace(QLatin1Char('\n'), QLatin1Char(' '));
      alt.replace(QLatin1Char('\r'), QLatin1Char(' '));
    }
    if (src.isEmpty()) {
      return p_md ? literal(alt, Context::Inline) : alt.toHtmlEscaped();
    }
    if (p_md) {
      return QStringLiteral("![") + literal(alt, Context::ImageAlt) + markdownDestination(src);
    }
    auto tag = QStringLiteral("<img src=\"") + src.toHtmlEscaped() + QStringLiteral("\" alt=\"") +
               alt.toHtmlEscaped() + QLatin1Char('"');
    if (p_image.width() > 0) {
      tag += QStringLiteral(" width=\"%1\"").arg(p_image.width());
    }
    if (p_image.height() > 0) {
      tag += QStringLiteral(" height=\"%1\"").arg(p_image.height());
    }
    return tag + QLatin1Char('>');
  }

  QString styledText(const QString &p_text, const QTextCharFormat &p_format, Context p_context,
                     bool p_md, bool p_heading) {
    if (p_text.isEmpty()) {
      return {};
    }
    const bool code = RichText::isInlineCodeFormat(p_format);
    const bool bold = !p_heading && p_format.fontWeight() >= QFont::Bold;
    const bool italic = p_format.fontItalic();
    const bool strike = p_format.fontStrikeOut();
    if (code && p_md) {
      return inlineCode(p_text);
    }
    // Formatted runs supply their own delimiters. Keep literal punctuation
    // inside them from closing a wrapper or matching across adjacent runs.
    if ((bold || italic || strike) && p_context != Context::LinkLabel) {
      p_context = Context::Inline;
    }
    QString text = p_md ? literal(p_text, p_context) : p_text.toHtmlEscaped();
    if (code) {
      text = QStringLiteral("<code>") + text + QStringLiteral("</code>");
    }
    if (bold) {
      text = p_md ? QStringLiteral("**") + text + QStringLiteral("**")
                  : QStringLiteral("<strong>") + text + QStringLiteral("</strong>");
    }
    if (italic) {
      text = p_md ? QLatin1Char('*') + text + QLatin1Char('*')
                  : QStringLiteral("<em>") + text + QStringLiteral("</em>");
    }
    if (strike) {
      text = p_md ? QStringLiteral("~~") + text + QStringLiteral("~~")
                  : QStringLiteral("<s>") + text + QStringLiteral("</s>");
    }
    if (p_format.fontUnderline() && !p_format.isAnchor()) {
      text = QStringLiteral("<u>") + text + QStringLiteral("</u>");
    }
    if (!p_md) {
      const auto css = textStyle(p_format);
      if (!css.isEmpty()) {
        text = QStringLiteral("<span style=\"%1\">").arg(css) + text + QStringLiteral("</span>");
      }
    }
    return text;
  }

  void inlines(const QTextBlock &p_block, bool p_md, Context p_context) {
    QString link;
    auto closeLink = [&] {
      if (!link.isEmpty()) {
        m_output += p_md ? markdownDestination(link) : QStringLiteral("</a>");
      }
    };
    for (auto it = p_block.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      const auto fmt = frag.charFormat();
      const auto href = linkDestination(fmt.anchorHref());
      if (link != href) {
        closeLink();
        link = href;
        if (p_md && m_output.endsWith(QLatin1Char('!'))) {
          m_output.insert(m_output.size() - 1, QLatin1Char('\\'));
        }
        if (!link.isEmpty()) {
          m_output +=
              p_md ? QStringLiteral("[")
                   : QStringLiteral("<a href=\"") + link.toHtmlEscaped() + QStringLiteral("\">");
        }
      }
      QString part;
      if (fmt.isImageFormat()) {
        part = image(fmt.toImageFormat(), p_md).repeated(frag.length());
      } else {
        const auto text = frag.text();
        const bool whole = frag.length() == p_block.length() - 1;
        const Context context = !link.isEmpty()                            ? Context::LinkLabel
                                : whole && p_context != Context::TableCell ? p_context
                                                                           : Context::Inline;
        const bool heading = p_block.blockFormat().headingLevel() > 0;
        if (!text.contains(QChar::LineSeparator)) {
          part = styledText(text, fmt, context, p_md, heading);
        } else {
          const auto lines = QStringView(text).split(QChar::LineSeparator);
          for (qsizetype i = 0; i < lines.size(); ++i) {
            if (i) {
              part += QStringLiteral("<br>");
            }
            part +=
                styledText(lines[i].toString(), fmt,
                           link.isEmpty() ? Context::Inline : Context::LinkLabel, p_md, heading);
          }
        }
        // Spaces between runs are not field edges. Preserve them as readable
        // separators rather than inserting character references in prose.
        if (p_md && !whole) {
          if (frag.position() > p_block.position() && part.startsWith(QLatin1String("&#32;"))) {
            part.replace(0, 5, QLatin1Char(' '));
          }
          if (frag.position() + frag.length() < p_block.position() + p_block.length() - 1 &&
              part.endsWith(QLatin1String("&#32;"))) {
            part.chop(5);
            part += QLatin1Char(' ');
          }
        }
      }
      if (p_md && p_context == Context::TableCell) {
        part.replace(QLatin1Char('|'), QStringLiteral("\\|"));
      }
      m_output += part;
    }
    closeLink();
  }

  void table(QTextTable &p_table, bool p_md) {
    // Pipe tables cannot express spans, nested frames or multi-block cells.
    for (int r = 0; p_md && r < p_table.rows(); ++r) {
      for (int c = 0; c < p_table.columns(); ++c) {
        const auto cell = p_table.cellAt(r, c);
        auto it = cell.begin();
        if (cell.rowSpan() != 1 || cell.columnSpan() != 1 || it == cell.end() ||
            it.currentFrame() || it.currentBlock().textList() ||
            RichText::isCodeBlockFormat(it.currentBlock().blockFormat()) || ++it != cell.end()) {
          p_md = false;
          break;
        }
      }
    }
    if (!p_md) {
      m_output += QStringLiteral("<table>\n");
    }
    for (int r = 0; r < p_table.rows(); ++r) {
      m_output += p_md ? QStringLiteral("|") : QStringLiteral("<tr>");
      for (int c = 0; c < p_table.columns(); ++c) {
        const auto cell = p_table.cellAt(r, c);
        if (cell.row() != r || cell.column() != c) {
          continue;
        }
        if (p_md) {
          m_output += QLatin1Char(' ');
          inlines(cell.begin().currentBlock(), true, Context::TableCell);
          m_output += QStringLiteral(" |");
        } else {
          const bool header = r < p_table.format().headerRowCount();
          m_output += header ? QStringLiteral("<th") : QStringLiteral("<td");
          if (cell.rowSpan() > 1) {
            m_output += QStringLiteral(" rowspan=\"%1\"").arg(cell.rowSpan());
          }
          if (cell.columnSpan() > 1) {
            m_output += QStringLiteral(" colspan=\"%1\"").arg(cell.columnSpan());
          }
          m_output += QLatin1Char('>');
          writeRange(cell.begin(), cell.end(), false);
          m_output += header ? QStringLiteral("</th>") : QStringLiteral("</td>");
        }
      }
      m_output += p_md ? QStringLiteral("\n") : QStringLiteral("</tr>\n");
      if (p_md && r == 0) {
        m_output += QLatin1Char('|') + QStringLiteral(" --- |").repeated(p_table.columns()) +
                    QLatin1Char('\n');
      }
    }
    m_output += p_md ? QStringLiteral("\n") : QStringLiteral("</table>\n");
  }

  void writeRange(QTextFrame::iterator p_it, QTextFrame::iterator p_end, bool p_md) {
    QVector<QTextList *> lists;
    const auto ordered = [](const QTextList *p_list) {
      return p_list->format().style() <= QTextListFormat::ListDecimal;
    };
    auto closeList = [&] {
      auto *list = lists.takeLast();
      if (!p_md) {
        m_output += ordered(list) ? QStringLiteral("</li></ol>\n") : QStringLiteral("</li></ul>\n");
      } else if (lists.isEmpty()) {
        m_output += QLatin1Char('\n');
      }
    };
    while (p_it != p_end && !m_failed && !m_stopped) {
      const auto block = p_it.currentBlock();
      auto *frame = p_it.currentFrame();
      ++p_it;
      auto *list = block.isValid() ? block.textList() : nullptr;
      while (!lists.isEmpty() &&
             (!list || (list != lists.last() &&
                        lists.last()->format().indent() >= list->format().indent()))) {
        closeList();
      }
      if (frame) {
        if (auto *grid = qobject_cast<QTextTable *>(frame)) {
          table(*grid, p_md);
        } else {
          writeRange(frame->begin(), frame->end(), p_md);
        }
        continue;
      }
      const auto fmt = block.blockFormat();
      if (list) {
        const bool numbered = ordered(list);
        if (lists.isEmpty() || lists.last() != list) {
          lists.append(list);
          if (!p_md) {
            m_output += numbered ? QStringLiteral("<ol start=\"%1\">").arg(list->format().start())
                                 : QStringLiteral("<ul>");
          }
        } else if (!p_md) {
          m_output += QStringLiteral("</li>\n");
        }
        if (p_md) {
          m_output += QString(4 * (lists.size() - 1), QLatin1Char(' '));
          m_output += numbered ? QString::number(list->itemNumber(block) + list->format().start()) +
                                     QStringLiteral(". ")
                               : QStringLiteral("- ");
        } else {
          m_output += QStringLiteral("<li") + blockStyle(fmt) + QLatin1Char('>');
        }
        const bool task = fmt.marker() != QTextBlockFormat::MarkerType::NoMarker;
        if (task) {
          const bool checked = fmt.marker() == QTextBlockFormat::MarkerType::Checked;
          if (p_md) {
            m_output += checked ? QStringLiteral("[x] ") : QStringLiteral("[ ] ");
          } else {
            m_output += checked ? QStringLiteral("<input type=\"checkbox\" disabled checked> ")
                                : QStringLiteral("<input type=\"checkbox\" disabled> ");
          }
        }
        inlines(block, p_md, task ? Context::TaskItem : Context::ListItem);
        if (p_md) {
          m_output += QLatin1Char('\n');
        }
        continue;
      }
      if (fmt.hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth)) {
        m_output += p_md ? QStringLiteral("***\n\n") : QStringLiteral("<hr>\n");
        continue;
      }
      if (RichText::isCodeBlockFormat(fmt)) {
        auto language = RichText::codeBlockLanguage(fmt);
        QString code = block.text();
        while (p_it != p_end && !p_it.currentFrame()) {
          const auto next = p_it.currentBlock();
          if (!RichText::isCodeBlockFormat(next.blockFormat()) ||
              RichText::codeBlockLanguage(next.blockFormat()) != language) {
            break;
          }
          code += QLatin1Char('\n') + next.text();
          ++p_it;
        }
        code.replace(QChar::LineSeparator, QLatin1Char('\n'));
        if (p_md) {
          const auto fence = ticks(code, 3);
          language = language.simplified().remove(QLatin1Char('`'));
          m_output += fence + language + QLatin1Char('\n') + code + QLatin1Char('\n') + fence +
                      QStringLiteral("\n\n");
        } else {
          m_output += QStringLiteral("<pre><code");
          if (!language.isEmpty()) {
            m_output += QStringLiteral(" class=\"language-%1\"").arg(language.toHtmlEscaped());
          }
          m_output += QLatin1Char('>') + code.toHtmlEscaped() + QStringLiteral("</code></pre>\n");
        }
        continue;
      }
      if (block.length() <= 1) {
        continue;
      }
      const bool quote = RichText::isBlockquoteFormat(fmt);
      const int level = qBound(0, fmt.headingLevel(), 6);
      if (quote) {
        m_output += p_md ? QStringLiteral("> ") : QStringLiteral("<blockquote>");
      }
      const auto tag = level ? QStringLiteral("h%1").arg(level) : QStringLiteral("p");
      if (!p_md) {
        m_output += QLatin1Char('<') + tag + blockStyle(fmt) + QLatin1Char('>');
      } else if (level) {
        m_output += QString(level, QLatin1Char('#')) + QLatin1Char(' ');
      }
      inlines(block, p_md, level ? Context::AtxHeading : Context::Paragraph);
      if (p_md) {
        m_output += QStringLiteral("\n\n");
      } else {
        m_output += QStringLiteral("</") + tag + QLatin1Char('>');
        if (quote) {
          m_output += QStringLiteral("</blockquote>");
        }
        m_output += QLatin1Char('\n');
      }
    }
    while (!lists.isEmpty()) {
      closeList();
    }
  }

  const ExportInput &m_input;
  bool m_markdown;
  const bool &m_stopped;
  QString m_output;
  QHash<QString, QString> m_sources;
};
} // namespace

bool RichTextExporter::renderSource(const ExportInput &p_input, ExportFormat p_format,
                                    const QString &p_outputFile) {
  return p_format == ExportFormat::Markdown && render(p_input, p_outputFile, true);
}

bool RichTextExporter::renderHtml(const ExportInput &p_input, const ExportHtmlRequest &p_request,
                                  const QString &p_outputFile) {
  if (p_request.options.m_htmlOption.m_useMimeHtmlFormat) {
    emit logRequested(tr("MIME HTML export is not supported for Rich Text."));
    return false;
  }
  return render(p_input, p_outputFile, false);
}

bool RichTextExporter::render(const ExportInput &p_input, const QString &p_outputFile,
                              bool p_markdown) {
  m_stopped = false;
  if (!QThread::isMainThread() || !p_input.content.isValidUtf16() ||
      !validateRichTextHtml(p_input.content.toUtf8())) {
    emit logRequested(tr("Cannot import rich text from %1.").arg(p_input.file.fileName));
    return false;
  }
  const auto document = RichText::documentFromHtml(p_input.content);
  if (!document) {
    emit logRequested(tr("Rich Text export requires a GUI application."));
    return false;
  }
  DocumentWriter writer(p_input, p_markdown, m_stopped);
  const auto result = writer.write(*document);
  const bool copied =
      !p_markdown ||
      (!writer.m_failed && !m_stopped &&
       ContentMediaUtils::copyRelativeImageFiles(writer.m_images, p_input.file.resourcePath,
                                                 p_outputFile, &writer.m_warnings));
  for (const auto &warning : std::as_const(writer.m_warnings)) {
    emit logRequested(warning);
  }
  if (writer.m_failed || !copied || m_stopped) {
    return false;
  }
  QSaveFile output(p_outputFile);
  const auto bytes = result.toUtf8();
  if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || m_stopped ||
      !output.commit()) {
    emit logRequested(tr("Failed to write file (%1): %2").arg(p_outputFile, output.errorString()));
    return false;
  }
  return true;
}
