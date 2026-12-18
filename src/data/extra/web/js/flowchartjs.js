class FlowchartJs extends GraphRenderer {
    constructor() {
        super();

        this.name = 'flowchartjs';

        this.graphDivClass = 'vx-flowchartjs-graph';

        this.extraScripts = [this.scriptFolderPath + '/flowchart.js/raphael.min.js',
                             this.scriptFolderPath + '/flowchart.js/flowchart.min.js'];

        this.langs = ['flow', 'flowchart'];

        // Fully synchronous and in-page: without a bound, the whole document is
        // rendered inside a single task and nothing is painted until it ends.
        // See GraphRenderer.concurrencyLimit.
        this.concurrencyLimit = 8;
    }

    initializeRenderer() {
        if (typeof Raphael === 'undefined' || typeof flowchart === 'undefined'
            || typeof flowchart.parse !== 'function') {
            throw new Error('Flowchart.js library is not available');
        }
    }
    // Render @p_node as Flowchart.js graph.
    // Return true on success.
    renderOne(p_node, p_idx) {
        const generation = this.passGeneration;
        let graph = null;
        try {
            graph = flowchart.parse(p_node.textContent);
        } catch (p_err) {
            console.error('failed to render Flowchart.js', p_err);
            this.finishRenderingOne(generation, p_idx);
            return false;
        }

        if (!graph) {
            this.finishRenderingOne(generation, p_idx);
            return false;
        }

        // Create a div container.
        let graphDiv = document.createElement('div');
        graphDiv.id = 'vx-flowchartjs-graph-' + p_idx;
        graphDiv.classList.add(this.graphDivClass);

        Utils.checkSourceLine(p_node, graphDiv);

        let childNode = p_node;
        let parentNode = p_node.parentNode;
        if (parentNode.tagName.toLowerCase() == 'pre') {
            childNode = parentNode;
            parentNode = parentNode.parentNode;
        }
        parentNode.replaceChild(graphDiv, childNode);

        // Draw on it after adding div to page.
        try {
            graph.drawSVG(graphDiv.id);
            if (window.vxOptions.protectedView || window.vxOptions.strictDocument) {
                DocumentRenderer.sanitizeProtectedSvg(graphDiv.firstElementChild);
            } else if (window.vxOptions.protectFromXss) {
                DocumentRenderer.sanitizeDiagramSvg(graphDiv.firstElementChild);
            }
            window.vxImageViewer.setupSVGToView(graphDiv.children[0], true);
        } catch (p_err) {
            console.error('failed to draw Flowchart.js SVG', p_err);
            parentNode.replaceChild(childNode, graphDiv);
            this.finishRenderingOne(generation, p_idx);
            return false;
        }

        this.finishRenderingOne(generation, p_idx);
        return true;
    }

    // Render a graph from @p_text.
    // Will append a div to @p_container and return the div.
    // p_callback(graphDiv).
    renderText(p_container, p_text, p_idx, p_callback) {
        let graph = null;

        try {
            graph = flowchart.parse(p_text);
        } catch (p_err) {
            console.error('failed to render Flowchart.js', p_err);
            graph = null;
        }

        if (!graph) {
            p_callback(null);
            return;
        }

        // Create a div container.
        let graphDiv = document.createElement('div');
        graphDiv.id = 'vx-flowchartjs-graph-stand-alone-' + p_idx;

        p_container.appendChild(graphDiv);

        // Draw on it after adding div to page.
        try {
            graph.drawSVG(graphDiv.id);
        } catch (p_err) {
            console.error('failed to draw Flowchart.js SVG', p_err);
            p_container.removeChild(graphDiv);
            return null;
        }

        this.fixStandAloneGraph(graphDiv.firstElementChild);
        if (window.vxOptions.protectedView || window.vxOptions.strictDocument) {
            DocumentRenderer.sanitizeProtectedSvg(graphDiv.firstElementChild);
        } else if (window.vxOptions.protectFromXss) {
            DocumentRenderer.sanitizeDiagramSvg(graphDiv.firstElementChild);
        }

        p_callback(graphDiv);
    }

    // Raphael will reuse some global unique marker.
    // We need to insert it into the graph to make it stand-alone.
    // @p_graph: the <svg> node.
    fixStandAloneGraph(p_graph) {
        let markerBlock = document.getElementById('raphael-marker-block');
        if (!p_graph.contains(markerBlock)) {
            let clonedMarkerBlock = markerBlock.cloneNode(true);
            let defs = p_graph.getElementsByTagName('defs');
            if (defs.length > 0) {
                defs[0].insertAdjacentElement('afterbegin', clonedMarkerBlock);
            }
        }
    }
}

window.vxcore.registerWorker(new FlowchartJs());
