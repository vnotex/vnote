#include "locationlist2.h"

#include <QItemSelectionModel>
#include <QLabel>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <models/searchresultmodel.h>
#include <utils/widgetutils.h>
#include <views/searchresultdelegate.h>
#include <views/searchresultview.h>

#include "inlinebanner.h"
#include "propertydefs.h"

using namespace vnotex;

LocationList2::LocationList2(ServiceLocator &p_services, QWidget *p_parent,
                             Presentation p_presentation, LocationList2 *p_sharedResults)
    : QFrame(p_parent), m_services(p_services) {
  setupUI(p_presentation, p_sharedResults);
  setupConnections();
}

LocationList2::~LocationList2() = default;

SearchResultModel *LocationList2::getModel() { return m_model; }

void LocationList2::clear() { m_model->clear(); }

void LocationList2::setupUI(Presentation p_presentation, LocationList2 *p_sharedResults) {
  const bool sidebar = p_presentation == Presentation::Sidebar;
  auto *mainLayout = new QVBoxLayout(this);
  mainLayout->setContentsMargins(0, 0, 0, 0);
  mainLayout->setSpacing(0);

  m_truncatedBanner =
      new InlineBanner(InlineBanner::Severity::Warning, tr("Results truncated"), this);
  m_truncatedBanner->hide();
  mainLayout->addWidget(m_truncatedBanner);

  m_stackedWidget = new QStackedWidget(this);

  m_placeholderLabel = new QLabel(tr("No search results"), this);
  m_placeholderLabel->setAlignment(Qt::AlignCenter);
  // Muted, but NOT setEnabled(false): an empty-state message is ordinary
  // information, not an unavailable control, and the themes style QLabel
  // unconditionally so the disabled palette role would never reach it.
  WidgetUtils::setPropertyDynamically(m_placeholderLabel, PropertyDefs::c_mutedText, true);
  m_stackedWidget->addWidget(m_placeholderLabel);

  m_model = p_sharedResults ? p_sharedResults->getModel() : new SearchResultModel(this);
  m_view = new SearchResultView(this, sidebar);
  m_view->setAccessibleName(tr("Search results"));
  m_delegate = new SearchResultDelegate(m_view, sidebar);
  m_view->setItemDelegate(m_delegate);
  m_view->setModel(m_model);
  if (p_sharedResults) {
    auto *unusedSelection = m_view->selectionModel();
    m_view->setSelectionModel(p_sharedResults->m_view->selectionModel());
    delete unusedSelection;
  } else {
    m_view->selectionModel()->setParent(m_model);
  }
  setFocusProxy(m_view);
  m_stackedWidget->addWidget(m_view);

  mainLayout->addWidget(m_stackedWidget);

  updatePlaceholder();
}

void LocationList2::setupConnections() {
  connect(m_view, &SearchResultView::resultActivated, this, &LocationList2::resultActivated);
  connect(m_view, &SearchResultView::contextMenuRequested, this,
          &LocationList2::contextMenuRequested);

  connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this,
          [this]() { emit selectedResultsChanged(m_view->selectionModel()->selectedRows(0)); });
  connect(m_model, &QAbstractItemModel::modelReset, this, [this]() {
    emit selectedResultsChanged({});
    updatePlaceholder();
  });
  connect(m_model, &QAbstractItemModel::rowsInserted, this, &LocationList2::updatePlaceholder);
  connect(m_model, &QAbstractItemModel::rowsRemoved, this, &LocationList2::updatePlaceholder);
}

void LocationList2::updatePlaceholder() {
  const bool hasResults = m_model->rowCount() > 0;
  const bool truncated = hasResults && m_model->isTruncated();
  m_stackedWidget->setCurrentIndex(hasResults ? 1 : 0);
  m_truncatedBanner->setVisible(truncated);
}
