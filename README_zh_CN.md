<h1 align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="pics/vnote-wordmark-dark.png">
    <img src="pics/vnote-wordmark.png" alt="VNote" width="560">
  </picture>
</h1>

![CI-Windows](https://github.com/vnotex/vnote/actions/workflows/ci-win.yml/badge.svg?branch=master) ![CI-Linux](https://github.com/vnotex/vnote/actions/workflows/ci-linux.yml/badge.svg?branch=master) ![CI-MacOS](https://github.com/vnotex/vnote/actions/workflows/ci-macos.yml/badge.svg?branch=master)

[English](README.md)

[Gitee托管项目](https://gitee.com/vnotex/vnote)

一个舒适的笔记平台！

更多信息，请访问[VNote主页](https://docs.vnote.fun/zh)。

![VNote](src/data/core/logo/256x256/vnote.png)

## 简介
**VNote**是一个基于Qt的开源免费笔记应用，将笔记管理与出色的编辑体验相结合，支持多种文档格式。

VNote支持**Linux**、**Windows**和**macOS**平台，需要**Qt 6.9及以上版本**。不再支持Qt 5.15和Windows 7。

### 支持的格式
**VNote不只是Markdown编辑器——以下格式现已支持：**

* **Markdown**（`.md`、`.mkd`、`.rmd`、`.markdown`）：编写、编辑和预览Markdown笔记
* **AsciiDoc**（`.adoc`、`.asciidoc`、`.asc`）：编写笔记时可原地预览，也可切换到专用阅读视图
* **富文本**（`.vhtml`）：以所见即所得的方式设置文本格式，插入表格、图片和代码块
* **Typst**（`.typst`）：使用原生Typst编辑器编写和编辑排版文档，并实时预览PDF
* **纯文本和源代码**（`.txt`、`.log`、`.py`、`.cpp`、`.js`、`.json`、`.yaml`等）：编辑文本笔记、日志、代码和配置文件
* **待办清单**（`.todo`）：按列表管理任务，设置截止日期，并通过勾选子任务跟踪进度
* **Momo**（`.momo`）：快速记录、标记、筛选和浏览基于 Markdown 的速记
* **思维导图**（`.mmm`、`.emind`）：使用原生思维导图编辑器创建和编辑导图
* **PDF**（`.pdf`）：使用内置阅读器阅读PDF文档
* **图片**（`.png`、`.jpg`等）：使用内置图片查看器浏览图片

<img src="pics/vnote-md.png" alt="VNote Markdown 编辑器" width="800">

<img src="pics/vnote-mindmap.png" alt="VNote 思维导图编辑器" width="800">

<img src="pics/vnote-pdf.png" alt="VNote PDF 阅读器" width="800">

## 下载
基于`master`分支的[持续构建版本发布](https://github.com/vnotex/vnote/releases/tag/continuous-build)。

最新的[稳定版本发布](https://github.com/vnotex/vnote/releases/latest)，或者[Gitee发布](https://gitee.com/vnotex/vnote/releases)。

## 支持
* [GitHub Issues](https://github.com/vnotex/vnote/issues)；
* 邮件：`tamlokx at gmail.com`；
* 微信公众号：`vnotex`；

感谢这些[捐赠用户](https://github.com/vnotex/vnote/wiki/Donate-List)！

## 开发

前置依赖、环境配置和构建步骤，请参阅[开发指南](docs/development_zh_CN.md)。

## 许可
VNote遵循[GNU LGPLv3](https://opensource.org/licenses/LGPL-3.0)许可。

本项目附带的第三方素材及其许可要求的声明——Lucide（ISC/MIT）与 IconPark（Apache-2.0）
图标集——记录于 [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)。
