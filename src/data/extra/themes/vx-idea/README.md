<div style="font-size:50px"><span style="color: #ff0000">v</span><span style="color: #ff4000">n</span><span style="color: #ff7f00">o</span><span style="color: #00d2ff">t</span><span style="color: #00e980">e</span><span style="color: #4460a6">X</span><span style="color: #00ff00"> </span><span style="color: #00ff80">i</span><span style="color: #00ffff">d</span><span style="color: #5f9090">e</span><span style="color: #7548c8">a</span><span style="color: #8b00ff"> </span><span style="color: #c50080">t</span><span style="color: #ff0000">h</span><span style="color: #ff7f00">e</span><span style="color: #de4d67">m</span><span style="color: #bc1bce">e</span></div>



自定义方式参考[Vnote](https://tamlok.github.io/vnote/zh_cn/)官方文档：[主题和样式](https://tamlok.github.io/vnote/zh_cn/#!docs/%E7%94%A8%E6%88%B7/%E4%B8%BB%E9%A2%98%E5%92%8C%E6%A0%B7%E5%BC%8F.md)

`vx-idea`主题又名`石板灰`，适用于新版本[vnotex](https://vnotex.github.io/vnote/zh_cn/#!vnotex.md)版本；vnote 2.0` 版本请前往源仓库切换至` vnote 分支。


👉 尝鲜体验，请移步源仓库：https://gitee.com/uRick/vnote-idea-theme

## 1. 可选配置

### 1.1 代码高亮主题

编辑、阅读和导出的代码高亮统一使用 KSyntaxHighlighting。使用主题目录中的
`markdown-editor-highlight.theme` 定义 Markdown 代码颜色；未提供时使用
`editor-highlight.theme` 或 `palette.json` 元数据指定的原生主题，再回退到原生浅色/深色默认主题。

导出的“语法主题”可以跟随当前 Markdown 语法主题，也可以选择其他已注册的 KSyntax 主题。
文章布局仍由 `web.css` 控制；导出的代码样式会嵌入 HTML 或保存为相对链接的样式表，离线查看无需安装高亮引擎。

主题首选字体是`YaHei Consolas Hybrid`，可自行搜索下载安装。



### 1.2 alert组件增强

> 基于`vnotex`原生 `alert` 组件支持，引入图标增强，主要为编写技术文档适配，当前不支持 `alert-light`、`alert-success`。
效果如下：

![提示组件预览效果](tips_components/alert.png)

复制 `tips_components/style.css` 中样式然后追加至 `web.css` 文件尾即可。

## 2. 预览

(Theme preview image removed)

## 3. 鸣谢

- [tamlok](https://github.com/tamlok) - [VNote](https://github.com/tamlok/vnote)
