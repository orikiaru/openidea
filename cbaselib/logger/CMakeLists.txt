cmake_minimum_required(VERSION 2.6)

#logclient
set(LIBNAME logger)
set(LIBRARY ${LIBNAME}_static)
set(LIBRARY_M ${LIBNAME}_m_static)

set(LIBSRC 	
	src/oi_log_client.cpp
	src/oi_log_client_session.cpp
	src/oi_log.cpp
	src/oi_log_output.cpp
	)

add_library(${LIBRARY} STATIC ${LIBSRC})
add_library(${LIBRARY_M} STATIC ${LIBSRC})

target_include_directories(${LIBRARY} PUBLIC inc ../net/inc ../base/inc)
target_include_directories(${LIBRARY_M} PUBLIC inc ../net/inc ../base/inc)

target_compile_options(${LIBRARY} PUBLIC ${_CXX_OPTION_})
target_compile_options(${LIBRARY_M} PUBLIC ${_CXX_OPTION_})

target_compile_definitions(${LIBRARY} PUBLIC _SINGLE_THREAD_)

target_link_libraries(${LIBRARY} PRIVATE base_static net_static proto_static)
target_link_libraries(${LIBRARY_M} PRIVATE base_m_static net_m_static proto_m_static)
