cmake_minimum_required(VERSION 3.22.1)
project("texinject" LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_C_FLAGS   "${CMAKE_C_FLAGS} -ffunction-sections -fdata-sections -Os -fPIC")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -ffunction-sections -fdata-sections -Os -fPIC")
set(CMAKE_ASM_FLAGS "${CMAKE_ASM_FLAGS} -fPIC")
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -Wl,--gc-sections -Wl,--as-needed -Wl,-z,max-page-size=4096 -Wl,-z,noexecstack")
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

find_library(log-lib log)
find_library(dl-lib dl)

# ---------------------------------------------------------------------------
# 私有 CPython 2.7.13：只用来把 .py 编成游戏那个 opcode 表的字节码，
# 和游戏自己的解释器完全隔离，只有字节流跨过去。
# ---------------------------------------------------------------------------
add_subdirectory(python)

# ---------------------------------------------------------------------------
# Brotli：BDX / 无限压缩格式编解码，只有建筑导入导出用。
# ---------------------------------------------------------------------------
add_subdirectory(third_party_brotli)

# ---------------------------------------------------------------------------
# Dobby：建筑功能里有指令级插桩（DobbyInstrument），模块自己的 InlineHook
# 只能做头部跳转，表达不了，所以整套并存。
# ---------------------------------------------------------------------------
set(DOBBY_GENERATE_SHARED OFF CACHE BOOL "" FORCE)
set(DOBBY_DEBUG OFF CACHE BOOL "" FORCE)
set(Plugin.SymbolResolver OFF CACHE BOOL "" FORCE)
add_subdirectory(Dobby)

# xCrash：无尽纹理（ito）的崩溃收集（libxcrash.so / libxcrash_dumper.so）。
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/xcrash/cpp
                 ${CMAKE_CURRENT_BINARY_DIR}/xcrash)

# OpenSSL 静态库：.infcz 建筑格式的签名/加密，以及 net/Connection 的 TLS。
# 用 ito 自带的那套（含 libssl.a），TexInject 原来只有 libcrypto.a。
add_library(crypto STATIC IMPORTED)
set_target_properties(crypto PROPERTIES
        IMPORTED_LOCATION ${CMAKE_SOURCE_DIR}/third_party/openssl/lib/libcrypto.a)
add_library(ssl STATIC IMPORTED)
set_target_properties(ssl PROPERTIES
        IMPORTED_LOCATION ${CMAKE_SOURCE_DIR}/third_party/openssl/lib/libssl.a)

# ---------------------------------------------------------------------------
# QuickJS：无尽纹理的脚本引擎，只有 script/ 用。
# ---------------------------------------------------------------------------
add_library(quickjs STATIC
    third_party/quickjs/quickjs.c
    third_party/quickjs/cutils.c
    third_party/quickjs/dtoa.c
    third_party/quickjs/libregexp.c
    third_party/quickjs/libunicode.c
)
set_target_properties(quickjs PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(quickjs PRIVATE _GNU_SOURCE CONFIG_VERSION="2026-06-04")
target_compile_options(quickjs PRIVATE -Os -fvisibility=hidden -ffunction-sections -fdata-sections)

# ---------------------------------------------------------------------------
# 无尽纹理（ito）的 cJSON 扩展：带 valuestring_length / ParseLengthAware 等。
# 与 TexInject 自己 Json/cJSON.c 不兼容，include 路径里排前面。
# ---------------------------------------------------------------------------
add_library(ito_cjson STATIC third_party/cjson/cJSON.c)
set_target_properties(ito_cjson PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_options(ito_cjson PRIVATE -Os -fvisibility=hidden -ffunction-sections -fdata-sections)

# ---------------------------------------------------------------------------
# Rust 静态库：建筑格式解析（BDX/Litematic/Schematic/IBuild/Infinity）与 RPC。
# 只有 std，没有外部 crate，按模块内 rust/ 目录构建。
# ---------------------------------------------------------------------------
set(RUST_CRATE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../rust/infinite_rust")
set(RUST_TARGET_DIR "${CMAKE_CURRENT_BINARY_DIR}/rust-target")
set(RUST_TARGET_TRIPLE "aarch64-linux-android")
set(RUST_STATIC_LIB "${RUST_TARGET_DIR}/${RUST_TARGET_TRIPLE}/release/libinfinite_rust.a")
find_program(CARGO_EXECUTABLE cargo HINTS "$ENV{USERPROFILE}/.cargo/bin" "$ENV{HOME}/.cargo/bin" REQUIRED)
get_filename_component(CARGO_BIN_DIR "${CARGO_EXECUTABLE}" DIRECTORY)
find_program(RUSTC_EXECUTABLE rustc HINTS "${CARGO_BIN_DIR}" REQUIRED)
file(GLOB_RECURSE RUST_SOURCES CONFIGURE_DEPENDS "${RUST_CRATE_DIR}/src/*.rs" "${RUST_CRATE_DIR}/Cargo.toml")
add_custom_command(
    OUTPUT "${RUST_STATIC_LIB}"
    COMMAND "${CMAKE_COMMAND}" -E env
        "RUSTC=${RUSTC_EXECUTABLE}"
        "CARGO_TARGET_DIR=${RUST_TARGET_DIR}"
        "CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER=${CMAKE_C_COMPILER}"
        "CARGO_TARGET_AARCH64_LINUX_ANDROID_AR=${CMAKE_AR}"
        "RUSTFLAGS=-C relocation-model=pic"
        "${CARGO_EXECUTABLE}" build --manifest-path "${RUST_CRATE_DIR}/Cargo.toml" --release --target "${RUST_TARGET_TRIPLE}"
    DEPENDS ${RUST_SOURCES}
    COMMENT "Building Rust infinite_rust staticlib"
    VERBATIM
)
add_custom_target(infinite_rust_build DEPENDS "${RUST_STATIC_LIB}")
add_library(infinite_rust STATIC IMPORTED)
set_target_properties(infinite_rust PROPERTIES IMPORTED_LOCATION "${RUST_STATIC_LIB}")
add_dependencies(infinite_rust infinite_rust_build)

# ---------------------------------------------------------------------------
# 无尽纹理（ito）的 C++ 源文件列表（从 ito 的 CMakeLists 原样搬来）
# ---------------------------------------------------------------------------
include("${CMAKE_CURRENT_SOURCE_DIR}/infinite_sources.cmake")

add_library(texinject SHARED
        native-lib.cpp
        tp/FunctionsAddress.cpp
        plt/PltHook.cpp
        trace/IoTrace.cpp
        mount/ResourceSourceHook.cpp
        mem/MemRw.cpp
        hook/InlineHook.cpp
        game/LocalPlayerHook.cpp
        game/GameApi.cpp
        common/Arm64SignatureScanner.cpp
        common/Signatures.cpp
        common/PyFunctionsAddress.cpp
        scripts/PyHost.cpp
        scripts/ScriptRuntime.cpp

        ${INFINITE_SOURCES}

        # 无尽纹理的 edition（开源版）
        edition/cpp/EditionJni.cpp
        edition/cpp/EditionRuntime.cpp
        edition/cpp/game/ResourceRead.cpp
        edition/cpp/platform/auth/Session.cpp
        edition/cpp/platform/resource/OpenPackCipher.cpp
        )

target_include_directories(texinject PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/edition/cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/Dobby/include
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cjson
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/quickjs
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/openssl/include
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party_brotli/c/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../rust/infinite_rust/include)
find_library(z-lib z)
find_library(glesv3-lib GLESv3)
find_library(egl-lib EGL)

target_link_libraries(texinject
        ${log-lib} ${dl-lib}
        infinite_rust
        quickjs
        ito_cjson
        pyloader_python27_compiler
        build_import_brotli_decoder
        build_import_brotli_encoder
        ssl
        crypto
        dobby
        ${z-lib}
        ${glesv3-lib}
        ${egl-lib})
