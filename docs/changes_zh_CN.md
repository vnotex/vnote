## v4.18.0
本次功能版本基于 VNote 4.17.1，带来跨 Markdown、Typst 与思维导图的标题锚点链接搜索与跳转、WebDAV 远端集合接管与 TLS 证书校验跳过选项、笔记本路径变量展开、Windows 导出工具一键下载，以及编辑器与待办事项体验优化：

* **链接插入与锚点导航**
    * 插入链接对话框支持标题搜索（输入 `#` 搜索当前笔记标题，输入 `<文件>#` 搜索指定文件标题）
    * Typst 笔记支持 `#slug` 标题锚点导航与“复制链接”，阅读模式下点击 Typst 大纲条目可跳转至编译后的 PDF 预览对应位置
    * 思维导图笔记支持与 Markdown 一致的 `#nodeid` 锚点导航与“复制链接”
    * 延迟 Markdown 编辑模式下的锚点跳转直至标题列表发布完成，确保新打开笔记时能够可靠定位
* **Markdown 编辑与阅读**
    * 为 Markdown 阅读模式增加底部虚拟留白
    * 通过 vtextedit 支持行号点击与拖拽选择、无标签 PHP 围栏代码块语法高亮、适度隐藏模式末尾插入修复，以及更新表格菜单翻译
    * 在 `SimpleMarkdownEditor` 中遵循隐藏预设，并在 Markdown 阅读视图中恢复类似 Prism 的代码块内边距与外边距
* **待办事项与仪表盘**
    * `TodoTaskView` 中较长的任务标题支持自动换行显示
    * 对齐待办事项编辑器各列底部控制栏高度，并对齐待办事项挂件添加任务输入框与列表下拉框
    * 当待办事项挂件定位到默认关联文件时显示通知提示
* **同步与笔记本**
    * 新增 WebDAV 显式接管现有未受管远端集合功能，以及仅限 WebDAV 的忽略 TLS 证书错误选项（附带安全确认与克隆支持）（[#2809](https://github.com/vnotex/vnote/pull/2809)）
    * 在手动输入的笔记本根目录路径中展开开头的 `~` 与环境变量（`%VAR%`、`$VAR`、`${VAR}`），同时保留系统文件夹选择器选取路径的字面值（[#626](https://github.com/vnotex/vnote/issues/626)）
    * 为原生笔记本启用可取消的只读文件搜索与 vxcore 搜索性能优化
* **导出、外部程序与构建**
    * 在 Windows 导出对话框新增下载按钮及辅助脚本，可下载并解压 `wkhtmltopdf` 与 Pandoc 至 VNote 同级目录，已配置 `wkhtmltopdf` 路径时自动隐藏其下载按钮
    * 向外部程序与任务传递当前行号（`%2`）和列号（`%3`）以及文件路径（`%1`）（[#414](https://github.com/vnotex/vnote/issues/414)）
    * 在 Linux 上以 `mold`/`lld` 链接器自动检测（`VNOTE_USE_FAST_LINKER`）替代已弃用的 `ld.gold`（[#2811](https://github.com/vnotex/vnote/issues/2811)）
* **翻译**：更新简体中文（zh_CN）和日语（ja）翻译目录
