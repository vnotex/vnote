target_sources(vnote PRIVATE
    viewareacontroller.cpp viewareacontroller.h
    viewareaview.h
    workspacewrapper.cpp workspacewrapper.h
    notebooknodecontroller.cpp notebooknodecontroller.h
    notebooknodecontroller_reorder.cpp
    notebooknodecontroller_shareseam.cpp
    notebooknodecontroller_tagseam.cpp
    newnotebookcontroller.cpp newnotebookcontroller.h
    newnotecontroller.cpp newnotecontroller.h
    newfoldercontroller.cpp newfoldercontroller.h
    opennotebookcontroller.cpp opennotebookcontroller.h
    openvnote3notebookcontroller.cpp openvnote3notebookcontroller.h
    managenotebookscontroller.cpp managenotebookscontroller.h
    notebooksyncinfocontroller.cpp notebooksyncinfocontroller.h
    syncconflictcontroller.cpp syncconflictcontroller.h
    recyclebincontroller.cpp recyclebincontroller.h
    firstruncontroller.cpp firstruncontroller.h
    importfoldercontroller.cpp importfoldercontroller.h
    tagcontroller.cpp tagcontroller.h
    snippetcontroller.cpp snippetcontroller.h
    taskcontroller.cpp taskcontroller.h
    textviewwindowcontroller.cpp textviewwindowcontroller.h
    asciidocviewwindowcontroller.cpp asciidocviewwindowcontroller.h
    asciidocrendercontroller.cpp asciidocrendercontroller.h
    asciidocresourcecontroller.cpp asciidocresourcecontroller.h
    documentrenderqueue.h
    richtextviewwindowcontroller.cpp richtextviewwindowcontroller.h
    todoviewwindowcontroller.cpp todoviewwindowcontroller.h
    momoviewwindowcontroller.cpp momoviewwindowcontroller.h
    todostickercontroller.cpp todostickercontroller.h
    todobackingfile.cpp todobackingfile.h
    addtodotaskscontroller.cpp addtodotaskscontroller.h
    momostickercontroller.cpp momostickercontroller.h
    typstviewwindowcontroller.cpp typstviewwindowcontroller.h
    commentcontroller.cpp commentcontroller.h
    markdowncommentanchortracker.cpp markdowncommentanchortracker.h
    pdfviewwindowcontroller.cpp pdfviewwindowcontroller.h
    mindmapviewwindowcontroller.cpp mindmapviewwindowcontroller.h
    markdowneditorcontroller.cpp markdowneditorcontroller.h
    markdownwebjobcontroller.cpp markdownwebjobcontroller.h
    markdownrendercontroller.cpp markdownrendercontroller.h
    codeblockhighlightcontroller.cpp codeblockhighlightcontroller.h
    markdownviewwindowcontroller.cpp markdownviewwindowcontroller.h
    notelinkcontroller.cpp notelinkcontroller.h
    graphviewwindowcontroller.cpp graphviewwindowcontroller.h
    outlinecontroller.cpp outlinecontroller.h
    outlinesectioneditor.cpp outlinesectioneditor.h
    attachmentcontroller.cpp attachmentcontroller.h
    exportcontroller.cpp exportcontroller.h
    foldersharecontroller.cpp foldersharecontroller.h
    searchcontroller.cpp searchcontroller.h
    imagehostcontroller.cpp imagehostcontroller.h
    legacyimagemigrationcontroller.cpp legacyimagemigrationcontroller.h
    dashboardcontroller.cpp dashboardcontroller.h
    notificationrouter.cpp notificationrouter.h
    updatecontroller.cpp updatecontroller.h
    themecontroller.cpp themecontroller.h
    locationinputsearchcontroller.cpp locationinputsearchcontroller.h
)

if(WIN32)
    target_sources(vnote PRIVATE
        windowscontextmenucontroller.cpp windowscontextmenucontroller.h
    )
endif()

target_include_directories(vnote PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

