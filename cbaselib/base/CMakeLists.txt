cmake_minimum_required(VERSION 2.6)

set(LIBNAME base)
set(LIBRARY ${LIBNAME}_static)
set(LIBRARY_M ${LIBNAME}_m_static)

set(LIBSRC 	
	src/oi_blocking_pool.cpp
	src/oi_lock.cpp 
	src/oi_bytes.cpp 
	src/oi_thread.cpp 
	src/oi_bytes_stream.cpp
	src/oi_config.cpp
	src/oi_file.cpp
	src/oi_registry.cpp
	src/oi_app.cpp
	src/oi_coro.cpp
	src/oi_singleton.cpp
	)

add_library(${LIBRARY} STATIC ${LIBSRC})
add_library(${LIBRARY_M} STATIC ${LIBSRC})

target_include_directories(${LIBRARY} PUBLIC inc ../net/inc)
target_include_directories(${LIBRARY_M} PUBLIC inc ../net/inc)

target_compile_options(${LIBRARY} PUBLIC ${_CXX_OPTION_})
target_compile_options(${LIBRARY_M} PUBLIC ${_CXX_OPTION_})

target_compile_definitions(${LIBRARY} PUBLIC _SINGLE_THREAD_)

target_link_libraries(${LIBRARY} PRIVATE net_static timer_static logger_static)
target_link_libraries(${LIBRARY_M} PRIVATE net_m_static timer_m_static logger_m_static)
# proto 的注册客户端可能在第二轮才被拉入，仍需回到 base 解析服务表。
set_target_properties(${LIBRARY} ${LIBRARY_M} PROPERTIES LINK_INTERFACE_MULTIPLICITY 3)
