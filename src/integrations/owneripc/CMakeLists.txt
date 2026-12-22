add_library(vnote_owneripc_wire STATIC
  peer.cpp peer.h protocol.cpp protocol.h management.h
)
target_include_directories(vnote_owneripc_wire PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(vnote_owneripc_wire PUBLIC Qt6::Core Qt6::Network)
if(WIN32)
  target_link_libraries(vnote_owneripc_wire PRIVATE advapi32)
endif()

add_library(vnote_owner_management STATIC management.cpp managednodes.cpp managedtags.cpp)
target_link_libraries(vnote_owner_management PUBLIC vnote_owneripc_wire vnote_httpapi core_services)

add_library(vnote_owneripc_server STATIC owneripcserver.cpp owneripcserver.h)
target_link_libraries(vnote_owneripc_server PUBLIC vnote_owneripc_wire vnote_api vnote_owner_management)
