#ifndef LOCATIONLIST2_H
#define LOCATIONLIST2_H

#include <QFrame>
#include <QModelIndex>

#include <core/noncopyable.h>

class QLabel;
class QPoint;
class QStackedWidget;

namespace vnotex {

class InlineBanner;
class SearchResultDelegate;
class SearchResultModel;
class SearchResultView;
class ServiceLocator;

class LocationList2 : public QFrame, private Noncopyable {
  Q_OBJECT

public:
  enum class Presentation { Wide, Sidebar };

  explicit LocationList2(ServiceLocator &p_services, QWidget *p_parent = nullptr,
                         Presentation p_presentation = Presentation::Wide,
                         LocationList2 *p_sharedResults = nullptr);
  ~LocationList2() override;

  SearchResultModel *getModel();
  void clear();

signals:
  void resultActivated(const QModelIndex &p_index);
  void selectedResultsChanged(const QModelIndexList &p_indexes);
  void contextMenuRequested(const QModelIndex &p_index, const QPoint &p_globalPos);

private:
  void setupUI(Presentation p_presentation, LocationList2 *p_sharedResults);
  void setupConnections();
  void updatePlaceholder();

  ServiceLocator &m_services;

  SearchResultModel *m_model = nullptr;
  SearchResultView *m_view = nullptr;
  SearchResultDelegate *m_delegate = nullptr;

  QStackedWidget *m_stackedWidget = nullptr;
  QLabel *m_placeholderLabel = nullptr;
  InlineBanner *m_truncatedBanner = nullptr;
};

} // namespace vnotex

#endif // LOCATIONLIST2_H
