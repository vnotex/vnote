class ImageViewer {
    constructor() {
        this.viewImageClass = 'vx-image-view-image';
        this.loadGeneration = 0;
        this.activePointerId = null;
        this.dragMoved = false;
        this.naturalWidth = 0;
        this.naturalHeight = 0;
        this.scale = 1;
        this.fitMode = true;
        this.left = 0;
        this.top = 0;
        this.viewport = { width: 0, height: 0 };

        this.nativeAdapter = null;
        this.nativeRequestId = 0;
        this.nativeEpoch = 0;
        window.vxcore.on('ready', () => {
            this.setupImageViewBox();
        });
        window.vxcore.on('fullMarkdownRendered', () => {
            ++this.nativeRequestId;
        });
    }

    bindAdapter(p_adapter) {
        if (!p_adapter || this.nativeAdapter === p_adapter || !p_adapter.openImageView) {
            return;
        }
        this.nativeAdapter = p_adapter;
        if (typeof p_adapter.imageViewEpoch === 'number') {
            this.nativeEpoch = p_adapter.imageViewEpoch;
        }
        if (p_adapter.imageViewInvalidated && p_adapter.imageViewInvalidated.connect) {
            p_adapter.imageViewInvalidated.connect((epoch) => {
                if (typeof epoch === 'number') {
                    this.nativeEpoch = epoch;
                } else if (typeof p_adapter.imageViewEpoch === 'number') {
                    this.nativeEpoch = p_adapter.imageViewEpoch;
                }
                ++this.nativeRequestId;
            });
        }
    }

    setupImageViewBox() {
        if (this.initialized) {
            return true;
        }
        this.viewBoxContainer = document.getElementById('vx-image-view-box');
        this.viewBox = document.getElementById('vx-image-view');
        this.closeButton = document.getElementById('vx-image-view-close');
        this.controls = document.getElementById('vx-image-view-controls');
        this.zoomInButton = document.getElementById('vx-image-view-zoom-in');
        this.zoomOutButton = document.getElementById('vx-image-view-zoom-out');
        this.resetButton = document.getElementById('vx-image-view-reset');
        this.error = document.getElementById('vx-image-view-error');
        // Exported HTML and renderer harnesses need no modal markup.
        if (!this.viewBoxContainer || !this.viewBox || !this.closeButton || !this.controls
            || !this.zoomInButton || !this.zoomOutButton || !this.resetButton || !this.error) {
            return false;
        }
        this.initialized = true;
        for (const [button, key] of [[this.zoomInButton, 'image.zoomIn'],
                                    [this.zoomOutButton, 'image.zoomOut'],
                                    [this.resetButton, 'image.reset']]) {
            const label = window.vxI18n.tr(key);
            button.title = label;
            button.setAttribute('aria-label', label);
        }
        this.error.textContent = window.vxI18n.tr('image.error');
        this.zoomInButton.onclick = () => this.zoom(true);
        this.zoomOutButton.onclick = () => this.zoom(false);
        this.resetButton.onclick = () => this.resetZoom();
        this.controls.onclick = (e) => e.stopPropagation();
        this.closeButton.onclick = () => this.closeImageViewBox();
        this.viewBoxContainer.onclick = (e) => {
            if (e.target === this.viewBoxContainer && !this.dragMoved) {
                this.closeImageViewBox();
            }
        };
        this.viewBoxContainer.onpointerdown = (e) => {
            if (e.target === this.viewBoxContainer) {
                this.dragMoved = false;
            }
        };
        this.viewBoxContainer.addEventListener('wheel', (e) => {
            if (e.ctrlKey || e.target !== this.viewBox || !this.naturalWidth) {
                return;
            }
            if (e.deltaY) {
                this._zoomAt(e.deltaY < 0, e.clientX, e.clientY);
            }
            e.preventDefault();
            e.stopPropagation();
        }, { passive: false });
        this.viewBox.draggable = false;
        this.viewBox.decoding = 'sync';
        this.viewBox.ondragstart = (e) => e.preventDefault();
        this.viewBox.onpointerdown = (e) => {
            if (e.button !== 0 || this.activePointerId !== null || !this.naturalWidth) {
                return;
            }
            this.activePointerId = e.pointerId;
            this.dragMoved = false;
            this.pointerX = e.clientX;
            this.pointerY = e.clientY;
            this.viewBox.setPointerCapture(e.pointerId);
            this.viewBox.classList.add('vx-image-dragging');
            e.preventDefault();
        };
        this.viewBox.onpointermove = (e) => {
            if (e.pointerId !== this.activePointerId) {
                return;
            }
            const dx = e.clientX - this.pointerX;
            const dy = e.clientY - this.pointerY;
            this.dragMoved = this.dragMoved || dx !== 0 || dy !== 0;
            this.left += dx;
            this.top += dy;
            this.pointerX = e.clientX;
            this.pointerY = e.clientY;
            this._applyGeometry();
            e.preventDefault();
        };
        const endDrag = (e) => {
            if (e.pointerId === this.activePointerId) {
                this._endDrag();
            }
        };
        this.viewBox.onpointerup = endDrag;
        this.viewBox.onpointercancel = endDrag;
        this.viewBox.onlostpointercapture = endDrag;
        window.addEventListener('blur', () => this._endDrag());
        window.addEventListener('resize', () => this._resize());
        window.addEventListener('keydown', (e) => {
            if (e.key === 'Escape' && this.isViewingImage()) {
                this.closeImageViewBox();
                e.preventDefault();
                e.stopImmediatePropagation();
            }
        }, true);
        return true;
    }

    _endDrag() {
        const id = this.activePointerId;
        this.activePointerId = null;
        if (this.viewBox) {
            if (id !== null && this.viewBox.hasPointerCapture(id)) {
                this.viewBox.releasePointerCapture(id);
            }
            this.viewBox.classList.remove('vx-image-dragging');
        }
    }

    _detachLoad() {
        if (this.viewBox) {
            this.viewBox.onload = null;
            this.viewBox.onerror = null;
        }
    }

    closeImageViewBox() {
        ++this.loadGeneration;
        this._detachLoad();
        this._endDrag();
        if (this.viewBoxContainer) {
            this.viewBoxContainer.style.display = 'none';
        }
        if (this.viewBox) {
            this.viewBox.removeAttribute('src');
        }
    }

    isViewingImage() {
        return !!this.viewBoxContainer && this.viewBoxContainer.style.display === 'block';
    }

    _beginLoad(p_background) {
        this.closeImageViewBox();
        if (!this.setupImageViewBox()) {
            return null;
        }
        const generation = ++this.loadGeneration;
        this._detachLoad();
        this._endDrag();
        this.dragMoved = false;
        this.naturalWidth = this.naturalHeight = 0;
        this.scale = 1;
        this.fitMode = true;
        this.left = this.top = 0;
        this.viewBox.removeAttribute('src');
        this.viewBox.removeAttribute('style');
        this.viewBox.style.display = 'none';
        this.viewBox.style.backgroundColor = p_background;
        this.error.hidden = true;
        const colors = window.getComputedStyle(document.body);
        this.viewBoxContainer.style.setProperty('--vx-image-view-fg', colors.color);
        this.viewBoxContainer.style.setProperty('--vx-image-view-bg', colors.backgroundColor);
        this.viewBoxContainer.style.visibility = '';
        this.viewBoxContainer.style.display = 'block';
        this._resize();
        this._updateControls();
        return generation;
    }

    _loadImage(p_src, p_generation) {
        const current = () => p_generation === this.loadGeneration && this.isViewingImage();
        if (!current()) {
            return;
        }
        let settled = false;
        const publish = (failed) => {
            if (!current()) {
                return;
            }
            if (failed || this.viewBox.naturalWidth <= 0 || this.viewBox.naturalHeight <= 0) {
                this.viewBox.style.display = 'none';
                this.viewBox.removeAttribute('src');
                this.naturalWidth = this.naturalHeight = 0;
                this.error.hidden = false;
                this._updateControls();
            } else {
                this.naturalWidth = this.viewBox.naturalWidth;
                this.naturalHeight = this.viewBox.naturalHeight;
                this.resetZoom();
            }
            this.viewBoxContainer.style.visibility = '';
        };
        const finish = (failed) => {
            if (settled || !current()) {
                return;
            }
            settled = true;
            this._detachLoad();
            if (failed) {
                publish(true);
                return;
            }
            // decode() waits for pixels; a rejection alone does not invalidate a loaded SVG.
            this.viewBox.decode().then(() => publish(false), () => publish(false));
        };
        this.viewBox.onload = () => finish(false);
        this.viewBox.onerror = () => finish(true);
        if (!p_src) {
            finish(true);
            return;
        }
        this.viewBox.src = p_src;
        if (this.viewBox.complete) {
            finish(false);
        }
    }

    viewImage(p_imgSrc, p_background = 'transparent') {
        if (this.nativeAdapter && this.nativeAdapter.openImageView) {
            ++this.nativeRequestId;
            const generation = window.vxcore ? window.vxcore.documentGeneration : null;
            if (generation && p_imgSrc) {
                this.nativeAdapter.openImageView(generation, p_imgSrc, p_background || '',
                    this.nativeEpoch);
            }
            return;
        }
        const generation = this._beginLoad(p_background);
        if (generation !== null) {
            this._loadImage(p_imgSrc, generation);
        }
    }

    viewIMG(p_imgNode) {
        this.viewImage(p_imgNode.src);
    }

    _fitScale() {
        return Math.min(1, this.viewport.width / this.naturalWidth,
                        this.viewport.height / this.naturalHeight);
    }

    _updateControls() {
        const loaded = this.naturalWidth > 0 && this.naturalHeight > 0;
        this.zoomInButton.disabled = !loaded || this.scale >= 16;
        this.zoomOutButton.disabled = !loaded || this.scale <= Math.min(0.05, this._fitScale());
        this.resetButton.disabled = !loaded;
    }

    _applyGeometry() {
        if (!this.naturalWidth || !this.isViewingImage()) {
            return;
        }
        if (this.viewport.width <= 0 || this.viewport.height <= 0) {
            this.viewBox.style.display = 'none';
            return;
        }
        const width = this.naturalWidth * this.scale;
        const height = this.naturalHeight * this.scale;
        const clamp = (offset, image, viewport) => image <= viewport
            ? (viewport - image) / 2 : Math.max(viewport - image, Math.min(0, offset));
        this.left = clamp(this.left, width, this.viewport.width);
        this.top = clamp(this.top, height, this.viewport.height);
        Object.assign(this.viewBox.style, {
            width: width + 'px', height: height + 'px',
            left: this.left + 'px', top: this.top + 'px', display: 'block'
        });
        this._updateControls();
    }

    resetZoom() {
        this._endDrag();
        this.fitMode = true;
        if (!this.naturalWidth || !this.isViewingImage()) {
            return;
        }
        if (this.viewport.width <= 0 || this.viewport.height <= 0) {
            this.viewBox.style.display = 'none';
            return;
        }
        this.scale = this._fitScale();
        this.left = (this.viewport.width - this.naturalWidth * this.scale) / 2;
        this.top = (this.viewport.height - this.naturalHeight * this.scale) / 2;
        this._applyGeometry();
    }

    _zoomAt(p_zoomIn, p_x, p_y) {
        if (!this.naturalWidth || !this.isViewingImage()
            || this.viewport.width <= 0 || this.viewport.height <= 0) {
            return;
        }
        const scale = Math.max(Math.min(0.05, this._fitScale()),
                               Math.min(16, p_zoomIn ? this.scale * 1.25 : this.scale / 1.25));
        const ratio = scale / this.scale;
        this.left = p_x - (p_x - this.left) * ratio;
        this.top = p_y - (p_y - this.top) * ratio;
        this.scale = scale;
        this.fitMode = false;
        this._applyGeometry();
    }

    zoom(p_zoomIn) {
        this._zoomAt(p_zoomIn, this.viewport.width / 2, this.viewport.height / 2);
    }

    _resize() {
        if (!this.isViewingImage()) {
            return;
        }
        const previous = this.viewport;
        this.viewport = { width: this.viewBoxContainer.clientWidth,
                          height: this.viewBoxContainer.clientHeight };
        this.controls.style.left = Math.max(0, this.viewport.width - this.controls.offsetWidth - 12) + 'px';
        this.controls.style.top = Math.max(0, this.viewport.height - this.controls.offsetHeight - 12) + 'px';
        if (this.fitMode) {
            this.resetZoom();
        } else {
            this.left += (this.viewport.width - previous.width) / 2;
            this.top += (this.viewport.height - previous.height) / 2;
            this._applyGeometry();
        }
    }

    setupForAllImages(p_container) {
        ++this.nativeRequestId;
        if (this.isViewingImage()) {
            this.closeImageViewBox();
        }
        for (const image of p_container.getElementsByTagName('img')) {
            if (image !== this.viewBox) {
                this.setupIMGToView(image);
            }
        }
    }

    setupIMGToView(p_node) {
        if (!p_node || p_node.nodeName.toLowerCase() != 'img') {
            return;
        }

        p_node.classList.add(this.viewImageClass);
        let func = function(p_imageViewer, p_node) {
            let imageViewer = p_imageViewer;
            let node = p_node;
            return function() {
                imageViewer.viewIMG(node);
            };
        };
        p_node.ondblclick = func(this, p_node);
    };

    setupSVGToView(p_node, p_forceBackground = false) {
        // Strict documents disallow raw SVG data URLs in the JS fallback modal;
        // when a native adapter is bound, SVGs are rasterized to passive PNGs.
        if (window.vxOptions.strictDocument && !(this.nativeAdapter && this.nativeAdapter.openImageView)) {
            return;
        }
        if (!p_node || p_node.nodeName.toLowerCase() != 'svg') {
            return;
        }
        let onSVGDoubleClick = function(imageViewer, node, forceBackground, e) {
            e = e || window.event;
            let name = e.target.nodeName.toLowerCase();
            if (name != 'text' && name != 'tspan') {
                if (forceBackground) {
                    // Use <svg>'s parent's background color.
                    let svgNode = e.target;
                    while (svgNode && svgNode.nodeName.toLowerCase() != 'svg') {
                        svgNode = svgNode.parentNode;
                    }

                    if (svgNode) {
                        let style = window.getComputedStyle(svgNode.parentNode, null);
                        if (style.backgroundColor === 'rgba(0, 0, 0, 0)') {
                            imageViewer.viewSVG(node, '#ffffff');
                        } else {
                            imageViewer.viewSVG(node, style.backgroundColor);
                        }
                    }
                } else {
                    imageViewer.viewSVG(node);
                }

                e.preventDefault();
            }
        };

        p_node.classList.add(this.viewImageClass);
        let func = function(p_imageViewer, p_node, p_forceBackground) {
            let imageViewer = p_imageViewer;
            let node = p_node;
            let forceBackground = p_forceBackground;
            return function(e) {
                onSVGDoubleClick(imageViewer, node, forceBackground, e);
            };
        };
        p_node.ondblclick = func(this, p_node, p_forceBackground);
    };

    viewSVG(p_svgNode, p_background = 'transparent') {
        // XMLSerializer keeps SVG/foreignObject well formed; URI escaping preserves '#'.
        const svg = new XMLSerializer().serializeToString(p_svgNode);
        const src = 'data:image/svg+xml;charset=utf-8,' + encodeURIComponent(svg);
        if (this.nativeAdapter && this.nativeAdapter.openImageView) {
            const docGeneration = window.vxcore ? window.vxcore.documentGeneration : null;
            if (!docGeneration) {
                return;
            }
            const reqId = ++this.nativeRequestId;
            const epoch = this.nativeEpoch;
            const current = () => reqId === this.nativeRequestId && epoch === this.nativeEpoch &&
                window.vxcore && window.vxcore.documentGeneration === docGeneration;
            const sendNative = (url) => {
                if (!url || !current()) {
                    return;
                }
                this.nativeAdapter.openImageView(docGeneration, url, p_background || '', epoch);
            };
            const sendSvgFallback = () => {
                if (!current() || window.vxOptions.strictDocument) {
                    return;
                }
                if (window.vxOptions.protectedView) {
                    window.vxMarkdownAdapter.protectedImageUrl(src, sendNative);
                } else {
                    sendNative(src);
                }
            };
            // Rasterize via Chromium canvas so Mermaid foreignObject HTML labels render accurately
            // and strict documents only ever pass passive PNG bytes across the bridge.
            const rect = p_svgNode.getBoundingClientRect();
            const cssWidth = rect.width || p_svgNode.viewBox?.baseVal?.width || 0;
            const cssHeight = rect.height || p_svgNode.viewBox?.baseVal?.height || 0;
            if (cssWidth > 0 && cssHeight > 0) {
                const dpr = Math.min(2, window.devicePixelRatio || 1);
                const maxDim = 4096;
                const scale = Math.min(dpr, maxDim / cssWidth, maxDim / cssHeight);
                const w = Math.max(1, Math.round(cssWidth * scale));
                const h = Math.max(1, Math.round(cssHeight * scale));
                const img = new Image();
                img.onload = () => {
                    if (!current()) {
                        return;
                    }
                    try {
                        const canvas = document.createElement('canvas');
                        canvas.width = w;
                        canvas.height = h;
                        const ctx = canvas.getContext('2d');
                        if (!ctx) {
                            sendSvgFallback();
                            return;
                        }
                        if (p_background && p_background !== 'transparent') {
                            ctx.fillStyle = p_background;
                            ctx.fillRect(0, 0, w, h);
                        }
                        ctx.drawImage(img, 0, 0, w, h);
                        sendNative(canvas.toDataURL('image/png'));
                    } catch (e) {
                        sendSvgFallback();
                    }
                };
                img.onerror = sendSvgFallback;
                img.src = src;
                return;
            }
            sendSvgFallback();
            return;
        }
        if (window.vxOptions.protectedView) {
            const generation = this._beginLoad(p_background);
            if (generation === null) {
                return;
            }
            window.vxMarkdownAdapter.protectedImageUrl(src, (url) => {
                this._loadImage(url, generation);
            });
            return;
        }
        this.viewImage(src, p_background);
    }
}

window.vxImageViewer = new ImageViewer;
