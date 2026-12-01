include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# Optional viewer dependencies; the core engine and default build stay dependency-free.
# Pin both version and archive digest. TLS certificate verification stays enabled.
set(USE_TLS ON CACHE BOOL "Enable WebSocket TLS" FORCE)
set(USE_ZLIB OFF CACHE BOOL "Disable optional WebSocket compression" FORCE)
set(IXWEBSOCKET_INSTALL OFF CACHE BOOL "Do not install viewer dependency" FORCE)
FetchContent_Declare(ixwebsocket
    URL https://codeload.github.com/machinezone/IXWebSocket/tar.gz/refs/tags/v11.4.6
    URL_HASH SHA256=c024334f8e45980836c67008979a884d6dcc5ef067dd2eb1fa7241f4c17ddc32)
set(JSON_BuildTests OFF CACHE BOOL "Disable JSON library tests" FORCE)
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa)
FetchContent_MakeAvailable(ixwebsocket nlohmann_json)
