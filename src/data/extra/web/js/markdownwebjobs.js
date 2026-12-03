// Markdown algorithms are providers of the generic job protocol, not document RPCs.
(() => {
    let previewer = null;
    let turndown = null;
    let turndownLoadPromise = null;
    const scriptFolderPath = (document.currentScript && document.currentScript.src)
        ? Utils.parentFolder(document.currentScript.src)
        : (window.vxScriptFolderUrl || '');
    const jobs = window.vxWebJobs;
    const core = () => window.vxcore;
    const preview = () => {
        if (!previewer) {
            previewer = new GraphPreviewer(core(), core().inplacePreviewContainer);
        }
        return previewer;
    };

    const mathPreview = async (args, context, graph) => {
        const math = core().getWorker('math');
        if (math.renderer === 'typst') {
            await math.initialize();
            // A cancelled job waiting for initialization must not start native work.
            // Once submitted, the existing preview job still owns callback/raster drain.
            if (context.cancelled) {
                throw new Error('Preview cancelled');
            }
        }
        return graph ? preview().previewGraph(args, context) : preview().previewMath(args, context);
    };

    jobs.registerHandler('markdown.previewGraph', async (args, context) => {
        if (args.language === 'mathjax') {
            return mathPreview(args, context, true);
        }
        if (args.language === 'typst') {
            await core().getWorker('typst').initializeNative();
            if (context.cancelled) {
                throw new Error('Preview cancelled');
            }
        }
        return preview().previewGraph(args, context);
    });
    jobs.registerHandler('markdown.previewMath', (args, context) =>
        mathPreview(args, context, false));

    const ensureTurndownLoaded = async () => {
        if (typeof TurndownService !== 'undefined' && typeof turndownPluginGfm !== 'undefined') {
            return;
        }
        if (!scriptFolderPath) {
            throw new Error('Turndown library is unavailable');
        }
        if (!turndownLoadPromise) {
            turndownLoadPromise = Utils.loadScriptsAsync([
                scriptFolderPath + '/turndown/turndown.js',
                scriptFolderPath + '/turndown/turndown-plugin-gfm.js'
            ]);
        }
        await turndownLoadPromise;
        if (typeof TurndownService === 'undefined' || typeof turndownPluginGfm === 'undefined') {
            turndownLoadPromise = null;
            throw new Error('Turndown library is unavailable');
        }
    };

    jobs.registerHandler('markdown.htmlToMarkdown', async (args, context) => {
        await ensureTurndownLoaded();
        if (context.cancelled) {
            throw new Error('Conversion cancelled');
        }
        if (!turndown) {
            turndown = new TurndownConverter(core());
        }
        return turndown.turndown(args.source);
    });

    // Internal lifecycle operation, serialized after any cancelled render drains.
    jobs.registerHandler('markdown.releaseScope', (args) => {
        core().getWorker('math').releasePreviewScope(args.scope);
        core().getWorker('typst').cancelScope('preview:' + args.scope);
        return null;
    });

    window.vxMarkdownJobsRegistered = true;

    // Provider registration must finish before readiness can be announced. The
    // generic bridge may bind before or after window.load; it joins both barriers.
    const ready = () => jobs.setReady();
    core().on('ready', ready);
    if (core().initialized) {
        ready();
    }
})();
