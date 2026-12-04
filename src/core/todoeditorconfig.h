#ifndef VNOTEX_TODOEDITORCONFIG_H
#define VNOTEX_TODOEDITORCONFIG_H

#include "iconfig.h"

namespace vnotex {

enum class TodoSortOrder { Manual, Importance, DueDate, Title, AddedToMyDay, CreationDate };

class TodoEditorConfig : public IConfig {
public:
  TodoEditorConfig(IConfigMgr *p_mgr, IConfig *p_topConfig);

  void fromJson(const QJsonObject &p_jobj) override;
  QJsonObject toJson() const override;

  TodoSortOrder getSortOrder() const;
  void setSortOrder(TodoSortOrder p_order);
  bool getSortCompletedByCompletionDate() const;
  void setSortCompletedByCompletionDate(bool p_enabled);

private:
  TodoSortOrder m_sortOrder = TodoSortOrder::Manual;
  bool m_sortCompletedByCompletionDate = true;
};

} // namespace vnotex

#endif // VNOTEX_TODOEDITORCONFIG_H
