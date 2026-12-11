cmake_minimum_required(VERSION 3.10)

#开启编译详细信息
set(CMAKE_VERBOSE_MAKEFILE ON)

project(CPP_DEV)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
option(OI_IPC_SINGLE_THREAD "Build ipcclient and ipcserver with single-thread scheduling" OFF)
option(OI_ENABLE_TEST_HOOKS "Enable isolated regression fault injection (never enable in production)" OFF)

# Ninja 直接导出编译数据库；Visual Studio 构建时在本构建目录的 clangd 子目录刷新索引。
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL "Write compile_commands.json for clangd" FORCE)

include("${CMAKE_CURRENT_SOURCE_DIR}/framework.cmake")

set(MODULES_PATH ${CMAKE_SOURCE_DIR}/modules)
set(DEPOLY_PATH ${CMAKE_SOURCE_DIR}/deploy)
include_directories(${MODULES_PATH}/include)

set(OI_PROTO_CONFIG ${MODULES_PATH}/protoconfig)
# 协议正文可以有多份，按这个列表的顺序读入。名字和协议号在全部文件里不能重复。
set(OI_PROTO_FILES
    ${OI_PROTO_CONFIG}/db.proto
    ${OI_PROTO_CONFIG}/json.proto
    ${OI_PROTO_CONFIG}/rpc.proto
)
set(PROTO_INPUTS
    ${OI_PROTO_FILES}
    ${OI_PROTO_CONFIG}/module.proto
)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PROTO_INPUTS})

set(OI_MODULE_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/oi_modules.cmake")
execute_process(
    COMMAND "${PYTHON_BIN}" "${PROTO_TOOL_DIR}/main.py"
        "--pb-dispatch=${OI_PB_DISPATCH}"
        "--mysql-script-dir=${CMAKE_SOURCE_DIR}/module/mysql_script"
        "${OI_PROTO_CONFIG}/module.proto"
        "${MODULES_PATH}/include" "${MODULES_PATH}" "${DEPOLY_PATH}" "${OI_MODULE_MANIFEST}"
        -- ${OI_PROTO_FILES}
    RESULT_VARIABLE PROTO_GEN_RESULT
)
if(NOT "${PROTO_GEN_RESULT}" STREQUAL "0")
    message(FATAL_ERROR "Protocol and module generation failed: ${PROTO_GEN_RESULT}")
endif()
include("${OI_MODULE_MANIFEST}")

#设置可执行程序和库文件生成目录到 deploy/
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${DEPOLY_PATH}/ar)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${DEPOLY_PATH}/lib)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${DEPOLY_PATH}/bin)
set(LIBRARY_OUTPUT_PATH ${DEPOLY_PATH}/path)
oi_add_framework_programs("${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")

add_executable(db_link_test EXCLUDE_FROM_ALL cbaselib/db/tests/db_link_test.cpp)
if(OI_IPC_SINGLE_THREAD)
    target_link_libraries(db_link_test PRIVATE db_static)
else()
    target_link_libraries(db_link_test PRIVATE db_m_static)
endif()

# 模块名单由 module.proto 生成。
foreach(_mod IN LISTS OI_MODULES)
    add_subdirectory("${MODULES_PATH}/${_mod}")
    if(TARGET oi_clangd_db AND TARGET ${_mod})
        add_dependencies(${_mod} oi_clangd_db)
    endif()
endforeach()

if(OI_ENABLE_TEST_HOOKS AND TARGET logd)
    target_compile_definitions(logd PRIVATE OI_ENABLE_TEST_HOOKS)
endif()
if(OI_ENABLE_TEST_HOOKS AND TARGET ipcclient)
    target_compile_definitions(http_static PRIVATE OI_HTTP_RELEASE_TEST_HOOK)
    target_compile_definitions(http_m_static PRIVATE OI_HTTP_RELEASE_TEST_HOOK)
    target_compile_definitions(ipcclient PRIVATE OI_HTTP_RELEASE_TEST_HOOK)
endif()
if(OI_ENABLE_TEST_HOOKS AND OI_IPC_SINGLE_THREAD AND TARGET ipcclient)
    target_compile_definitions(net_static PRIVATE OI_ENABLE_BLOCKING_WAKE_TRACE)
    target_compile_definitions(ipcclient PRIVATE OI_ENABLE_BLOCKING_WAKE_TRACE)
endif()
