cmake_minimum_required(VERSION 3.20)
project(raden_jobshop LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# raden is header-only. Point these at the headers of its two dependencies.
# raden はヘッダオンリー。2 つの依存ライブラリのヘッダの場所を指定する。
set(BOOST_INCLUDE_DIR "" CACHE PATH "Directory that contains boost/ (Boost 1.90.0)")
set(SPDLOG_INCLUDE_DIR "" CACHE PATH "Directory that contains spdlog/ (spdlog 1.17.0)")
foreach(dir BOOST_INCLUDE_DIR SPDLOG_INCLUDE_DIR)
    if(NOT IS_DIRECTORY "${${dir}}")
        message(FATAL_ERROR "Set ${dir} (for example -D${dir}=/path/to/include).")
    endif()
endforeach()

add_executable(jobshop main.cpp)
target_include_directories(jobshop PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../src")
target_include_directories(jobshop SYSTEM PRIVATE "${BOOST_INCLUDE_DIR}" "${SPDLOG_INCLUDE_DIR}")

if(MSVC)
    # The library's messages and comments are UTF-8; template-heavy translation units need /bigobj.
    # ライブラリのメッセージとコメントは UTF-8。テンプレートの多い翻訳単位には /bigobj が要る。
    target_compile_options(jobshop PRIVATE /utf-8 /EHsc /bigobj /W3)
    target_compile_definitions(jobshop PRIVATE NOMINMAX)
else()
    target_compile_options(jobshop PRIVATE -Wall)
endif()
