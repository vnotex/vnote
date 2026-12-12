#include "richtextviewer.h"

#include <QActionGroup>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QJsonObject>
#include <QMenu>
#include <QMimeData>
#include <QWebChannel>
#include <QWebEnginePage>

#include "richtextvieweradapter.h"

#include <core/configmgr2.h>
#include <core/servicelocator.h>

using namespace vnotex;

RichTextViewer::RichTextViewer(RichTextViewerAdapter *p_adapter, ServiceLocator &p_services,
                               const QColor &p_background, qreal p_zoomFactor, QWidget *p_parent,
                               QWebEngineProfile *p_profile)
    : WebViewer(p_services.get<ConfigMgr2>(), p_background, p_zoomFactor, p_parent, p_profile),
      m_adapter(p_adapter) {
  Q_ASSERT(m_adapter);
  m_adapter->setParent(this);

  auto *channel = new QWebChannel(this);
  channel->registerObject(QStringLiteral("vxAdapter"), m_adapter);
  page()->setWebChannel(channel);

  connect(m_adapter, &RichTextViewerAdapter::copyHtmlRequested, this, [](const QString &p_html) {
    if (p_html.isEmpty()) {
      return;
    }
    auto *mime = new QMimeData();
    mime->setHtml(p_html);
    mime->setText(p_html);
    QGuiApplication::clipboard()->setMimeData(mime);
  });
  hideUnusedActions();
}

void RichTextViewer::hideUnusedActions() {
  const QWebEnginePage::WebAction hidden[] = {
      QWebEnginePage::Back,
      QWebEnginePage::Forward,
      QWebEnginePage::Reload,
      QWebEnginePage::Stop,
      QWebEnginePage::SavePage,
      QWebEnginePage::ViewSource,
      QWebEnginePage::OpenLinkInThisWindow,
      QWebEnginePage::OpenLinkInNewWindow,
      QWebEnginePage::OpenLinkInNewTab,
      QWebEnginePage::OpenLinkInNewBackgroundTab,
      QWebEnginePage::DownloadLinkToDisk,
      QWebEnginePage::DownloadImageToDisk,
      QWebEnginePage::DownloadMediaToDisk,
  };
  for (auto act : hidden) {
    if (auto *qact = pageAction(act)) {
      qact->setVisible(false);
    }
  }
}

void RichTextViewer::contextMenuEvent(QContextMenuEvent *p_event) {
  QMenu *menu = createStandardContextMenu();
  if (!menu) {
    return;
  }
  menu->setAttribute(Qt::WA_DeleteOnClose);

  const auto &st = m_adapter->selectionState();
  if (st.m_inTable) {
    menu->addSeparator();
    auto *tableMenu = menu->addMenu(tr("Table"));
    const bool writable = st.m_editable;

    auto addCmd = [this, tableMenu, writable](const QString &p_text, const QString &p_cmd,
                                              bool p_allowed) {
      auto *act = tableMenu->addAction(p_text);
      act->setEnabled(writable && p_allowed);
      connect(act, &QAction::triggered, this, [this, p_cmd]() { m_adapter->execCommand(p_cmd); });
      return act;
    };

    addCmd(tr("Merge Cells"), QStringLiteral("mergeCells"), st.m_canMergeCells);
    addCmd(tr("Split Cell"), QStringLiteral("splitCell"), st.m_canSplitCell);

    tableMenu->addSeparator();

    addCmd(tr("Insert Row Above"), QStringLiteral("addRowBefore"), st.m_canAddRowBefore);
    addCmd(tr("Insert Row Below"), QStringLiteral("addRowAfter"), st.m_canAddRowAfter);
    addCmd(tr("Delete Row"), QStringLiteral("deleteRow"), st.m_canDeleteRow);

    tableMenu->addSeparator();

    addCmd(tr("Insert Column Left"), QStringLiteral("addColumnBefore"), st.m_canAddColumnBefore);
    addCmd(tr("Insert Column Right"), QStringLiteral("addColumnAfter"), st.m_canAddColumnAfter);
    addCmd(tr("Delete Column"), QStringLiteral("deleteColumn"), st.m_canDeleteColumn);

    tableMenu->addSeparator();

    auto *alignMenu = tableMenu->addMenu(tr("Alignment"));
    auto *alignGroup = new QActionGroup(alignMenu);
    alignGroup->setExclusive(true);
    const struct {
      const char *m_value;
      QString m_text;
    } alignments[] = {
        {"", tr("Default")},
        {"left", tr("Left")},
        {"center", tr("Center")},
        {"right", tr("Right")},
    };
    const QString currentAlign = st.m_tableCellAlign.toLower();
    for (const auto &entry : alignments) {
      const QString val = QString::fromLatin1(entry.m_value);
      auto *act = alignMenu->addAction(entry.m_text);
      act->setCheckable(true);
      act->setChecked(currentAlign == val);
      act->setEnabled(writable);
      alignGroup->addAction(act);
      connect(act, &QAction::triggered, this, [this, val]() {
        m_adapter->execCommand(QStringLiteral("setTableCellAlign"),
                               QJsonObject{{QStringLiteral("align"), val}});
      });
    }

    tableMenu->addSeparator();

    auto *copyHtml = tableMenu->addAction(tr("Copy as HTML"));
    connect(copyHtml, &QAction::triggered, this,
            [this]() { m_adapter->execCommand(QStringLiteral("copyTableHtml")); });

    tableMenu->addSeparator();

    addCmd(tr("Delete Table"), QStringLiteral("deleteTable"), st.m_canDeleteTable);
  }

  menu->popup(p_event->globalPos());
}

void RichTextViewer::zoomIn() {
  const qreal factor = qMin(zoomFactor() + 0.1, 3.0);
  setZoomFactor(factor);
  emit zoomFactorChanged(factor);
}

void RichTextViewer::zoomOut() {
  const qreal factor = qMax(zoomFactor() - 0.1, 0.25);
  setZoomFactor(factor);
  emit zoomFactorChanged(factor);
}

void RichTextViewer::restoreZoom() {
  setZoomFactor(1.0);
  emit zoomFactorChanged(1.0);
}
