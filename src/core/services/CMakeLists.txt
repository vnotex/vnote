# Core services library
set(SERVICES_SOURCES
  activityservice.cpp
  activitystatsservice.cpp
  buffer2.cpp
  buffercoreservice.cpp
  bufferservice.cpp
  buffersavequeue.cpp
  commentservice.cpp
  commenttypes.cpp
  configcoreservice.cpp
  configservice.cpp
  searchcoreservice.cpp
  searchservice.cpp
  notearchiveassets.cpp
  notebookcoreservice.cpp
  notelinkservice.cpp
  noteoperationservice.cpp
  nodetransferservice.cpp
  notebookiogate.cpp
  historyservice.cpp
  notificationservice.cpp
  snippetcoreservice.cpp
  tagcoreservice.cpp
  tagservice.cpp
  filetypecoreservice.cpp
  filetype.cpp
  foldermetadatavalidator.cpp
  foldersharepackager.cpp
  folderbundleimporter.cpp
  templateservice.cpp
  htmltemplateservice.cpp
  hookmanager.cpp
  imagehostservice.cpp
  imagehostworker.cpp
  workspacecoreservice.cpp
  shellexecution.cpp
  task.cpp
  taskservice.cpp
  taskvariablemgr.cpp
  vnote3migrationservice.cpp
  synccredentialsstore.cpp
  syncops.cpp
  syncservice.cpp
  syncsettings.cpp
  syncstateclassifier.cpp
  syncerrorpresenter.cpp
  syncworkqueuemanager.cpp
  eventbridge.cpp
  themepackageservice.cpp
  updateservice.cpp
  yearinreviewreportservice.cpp
  ${CMAKE_SOURCE_DIR}/src/core/hookevents.cpp
  ${CMAKE_SOURCE_DIR}/src/core/storageownership.cpp
  ${CMAKE_SOURCE_DIR}/src/core/storageownership.h
  ${CMAKE_SOURCE_DIR}/src/core/error.cpp
  ${CMAKE_SOURCE_DIR}/src/core/logging.cpp
  ${CMAKE_SOURCE_DIR}/src/core/markdownwebglobaloptions.cpp
  ${CMAKE_SOURCE_DIR}/src/core/htmltemplateutils.cpp
  ${CMAKE_SOURCE_DIR}/src/core/searchresulttypes.cpp
  ${CMAKE_SOURCE_DIR}/src/utils/fileutils2.cpp
  ${CMAKE_SOURCE_DIR}/src/utils/markdownlinkrewriter.cpp
  ${CMAKE_SOURCE_DIR}/src/utils/pathutils.cpp
  ${CMAKE_SOURCE_DIR}/src/utils/utils.cpp
  ${CMAKE_SOURCE_DIR}/src/utils/webutils.cpp
  ${CMAKE_SOURCE_DIR}/src/imagehost/iimagehostprovider.cpp
  ${CMAKE_SOURCE_DIR}/src/imagehost/imagehostpath.cpp
  ${CMAKE_SOURCE_DIR}/src/imagehost/customcommandprovider.cpp
  ${CMAKE_SOURCE_DIR}/src/imagehost/githubprovider.cpp
  ${CMAKE_SOURCE_DIR}/src/imagehost/giteeprovider.cpp
)

set(SERVICES_HEADERS
  buffer2.h
  buffercoreservice.h
  bufferservice.h
  buffersavequeue.h
  commentservice.h
  commenttypes.h
  activityservice.h
  activitystatsservice.h
  ibuffercoreservice.h
  isyncnotebookservice.h
  configcoreservice.h
  configservice.h
  searchcoreservice.h
  searchservice.h
  notebookcoreservice.h
  notearchiveassets.h
  notelinkservice.h
  noteoperationservice.h
  nodetransferservice.h
  notebookiogate.h
  historyservice.h
  notificationservice.h
  snippetcoreservice.h
  tagcoreservice.h
  tagservice.h
  filetypecoreservice.h
  filetype.h
  foldermetadatavalidator.h
  foldersharepackager.h
  folderbundleimporter.h
  templateservice.h
  htmltemplateservice.h
  hookmanager.h
  imagehostservice.h
  imagehostworker.h
  workspacecoreservice.h
  shellexecution.h
  task.h
  taskservice.h
  taskvariablemgr.h
  itaskcontext.h
  vnote3migrationservice.h
  synccredentialsstore.h
  syncops.h
  syncservice.h
  syncsettings.h
  syncstateclassifier.h
  syncerrorpresenter.h
  syncworkqueuemanager.h
  synclog.h
  eventbridge.h
  themepackageservice.h
  updateservice.h
  yearinreviewreportservice.h
  ${CMAKE_SOURCE_DIR}/src/core/logging.h
  ${CMAKE_SOURCE_DIR}/src/core/notebookresulttypes.h
  ${CMAKE_SOURCE_DIR}/src/utils/markdownlinkrewriter.h
)

add_library(core_services STATIC ${SERVICES_SOURCES} ${SERVICES_HEADERS})

# LOAD-BEARING: core_services deliberately links NEITHER Qt::Widgets NOR VTextEdit.
#
# core_services is a STATIC lib consumed by ~80 pure-core test executables. Linking
# VTextEdit (a SHARED lib that links Qt::Widgets PUBLIC) forced every one of those
# targets to ship VTextEdit.dll next to the test exe and dragged QtWidgets into a
# layer that has no business owning GUI code.
#
# If you find yourself needing a QMessageBox / QInputDialog / QWidget here, do one
# of the following INSTEAD of adding the link:
#   1. Move the code to the widget layer (src/widgets/) - see MainWindowTaskContext.
#   2. Use NotificationService (Qt-Widgets-free in-memory notification store).
#   3. Propagate the information in-band via the HookContext out-param overload of
#      HookManager::doAction, and let the caller render it.
#
# Qt::Gui IS allowed (QGuiApplication, QFontDatabase, QKeySequence, QImageReader).
# Network access goes through core_net, not VTextEdit.

# Task::decodeText uses QTextCodec, which lives in Qt6::Core5Compat.
target_link_libraries(core_services PUBLIC Qt6::Core5Compat)

target_link_libraries(core_services
  PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Network
    Qt6::Concurrent
    vxcore
    # core_net must stay PUBLIC: githubprovider.h / giteeprovider.h expose
    # vnotex::NetworkReply in their signatures, so consumers need the type.
    core_net
  PRIVATE
    # T6 (notebook-explorer-drag-reorder): NotebookCoreService::buildOrderedJson
    # uses nlohmann::json to build the {folders, files} payload consumed by
    # vxcore_folder_set_children_order. The target is the INTERFACE library
    # exposed by libs/vxcore/third_party/CMakeLists.txt.
    nlohmann_json
)

target_include_directories(core_services
  PUBLIC
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/libs/vxcore/include
    ${CMAKE_SOURCE_DIR}/libs/vxcore/src
)

set_target_properties(core_services PROPERTIES
  AUTOMOC ON
)

# Platform-appropriate zlib for bounded theme ZIP extraction (matches
# libs/vxcore/third_party/CMakeLists.txt so we never introduce a second copy of
# zlib or collide with Qt WebEngine on Linux).
if(TARGET zlib)
  target_link_libraries(core_services PRIVATE $<TARGET_OBJECTS:zlib>)
  target_include_directories(core_services PRIVATE
    ${CMAKE_SOURCE_DIR}/libs/vxcore/third_party/libgit2/deps/zlib
  )
else()
  find_package(ZLIB REQUIRED)
  target_link_libraries(core_services PRIVATE ZLIB::ZLIB)
endif()

# QtKeychain integration for SyncCredentialsStore (per ADR-9, no plaintext fallback).
# VNOTE_KEYCHAIN_AVAILABLE is set by the top-level CMakeLists.txt when QtKeychain
# is found (system find_package OR FetchContent build).
if(VNOTE_KEYCHAIN_AVAILABLE)
  target_compile_definitions(core_services PRIVATE VNOTE_KEYCHAIN_AVAILABLE)
  if(TARGET Qt6Keychain::Qt6Keychain)
    target_link_libraries(core_services PRIVATE Qt6Keychain::Qt6Keychain)
  elseif(TARGET qt6keychain)
    target_link_libraries(core_services PRIVATE qt6keychain)
  endif()
  # FetchContent path: QtKeychain's CMakeLists.txt only sets INSTALL_INTERFACE
  # include directories, so consumers via add_subdirectory / FetchContent must
  # add the source + binary dirs explicitly to find <keychain.h> and
  # <qkeychain_export.h>. System find_package path already propagates includes
  # via the imported target's INTERFACE_INCLUDE_DIRECTORIES.
  if(qtkeychain_SOURCE_DIR)
    target_include_directories(core_services PRIVATE
      ${qtkeychain_SOURCE_DIR}
      ${qtkeychain_BINARY_DIR}
    )
  endif()
endif()
