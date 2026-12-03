/*
    The main object that will be provided to all scripts in VNoteX.
    TODO: Maintain a list of workers.

    Events:
        - initialized()
        - ready()
*/

class VXCore extends EventEmitter {
    constructor() {
        super();

        this.kickedOff = false;

        this.initialized = false;
        this.initializing = false;
        this.domReady = document.readyState !== 'loading';

        this.os = VXCore.detectOS();

        if (!this.domReady) {
            document.addEventListener('DOMContentLoaded', () => {
                console.log('DOMContentLoaded finished');

                this.domReady = true;
                this.tryInitialize();
            }, {once: true});
        }
    }

    // Subclasses may require a transport as well as the loaded DOM. Both
    // prerequisite owners call this barrier; neither initializes helpers alone.
    canInitialize() {
        return true;
    }

    tryInitialize() {
        if (this.initialized || this.initializing || !this.domReady || !this.canInitialize()) {
            return;
        }
        this.initializing = true;
        try {
            this.initOnLoad();
            this.initialized = true;
        } finally {
            this.initializing = false;
        }
        this.emit('initialized');
        this.emit('ready');
    }

    // Base implementation of initOnLoad - can be overridden by subclasses
    initOnLoad() {
        // Base class does nothing - subclasses should override this method
    }

    static detectOS() {
        let osName="Unknown OS";
        if (navigator.appVersion.indexOf("Win")!=-1) {
            osName="Windows";
        } else if (navigator.appVersion.indexOf("Mac")!=-1) {
            osName="MacOS";
        } else if (navigator.appVersion.indexOf("X11")!=-1) {
            osName="UNIX";
        } else if (navigator.appVersion.indexOf("Linux")!=-1) {
            osName="Linux";
        }
        return osName
    }
}
