add_qt_test(test_cli_http SOURCES test_cli_http.cpp GUILESS LINKS vnote_api Qt6::Network)
add_dependencies(test_cli_http vnote-cli)
target_compile_definitions(test_cli_http PRIVATE VNOTE_CLI_PATH="$<TARGET_FILE:vnote-cli>")
