#ifndef NOTELINKEXTRACTORS_H
#define NOTELINKEXTRACTORS_H

namespace vnotex {

class NotebookCoreService;

// Registers application-level format link extractors (MindMap via m3, Typst via VTextEdit)
// onto the vxcore context without coupling core_services or vxcore to those format libraries.
void registerNoteLinkExtractors(NotebookCoreService &p_notebooks);

} // namespace vnotex

#endif // NOTELINKEXTRACTORS_H
