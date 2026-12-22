add_executable(vnote-cli
    main.cpp
    commandline.cpp commandline.h
    commands/readcommands.cpp
    commands/writecommands.cpp
    operations.cpp operations.h
    httpclient.cpp httpclient.h
    notebookclient.cpp notebookclient.h ipcclient.cpp
    localclient.cpp
    output.cpp output.h
)
target_compile_features(vnote-cli PRIVATE cxx_std_17)
target_compile_definitions(vnote-cli PRIVATE VNOTE_CLI_VERSION="${PROJECT_VERSION}")
target_link_libraries(vnote-cli PRIVATE vnote_owneripc_wire vnote_httpapi core_services
    Qt6::Core Qt6::Network)
