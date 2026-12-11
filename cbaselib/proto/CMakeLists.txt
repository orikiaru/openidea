cmake_minimum_required(VERSION 2.6)

set(LIBNAME proto)
set(LIBRARY ${LIBNAME}_static)
set(LIBRARY_M ${LIBNAME}_m_static)

set(LIBSRC 	
	src/oi_rpc_call.cpp
	src/oi_registry_client.cpp
	src/oi_registry_static.cpp
	src/oi_rpc_peer.cpp
	src/oi_rpc_route.cpp
	src/oi_parser.cpp
	src/oi_json_wire.cpp
	src/oi_rpc_session.cpp
	src/oi_rpc_session_manager.cpp
	)

add_library(${LIBRARY} STATIC ${LIBSRC})
add_library(${LIBRARY_M} STATIC ${LIBSRC})

target_include_directories(${LIBRARY} PUBLIC inc ../net/inc)
target_include_directories(${LIBRARY_M} PUBLIC inc ../net/inc)

target_compile_options(${LIBRARY} PUBLIC ${_CXX_OPTION_})
target_compile_options(${LIBRARY_M} PUBLIC ${_CXX_OPTION_})

target_compile_definitions(${LIBRARY} PUBLIC _SINGLE_THREAD_)

target_link_libraries(${LIBRARY} PRIVATE jsoncpp_static base_static net_static timer_static logger_static)
target_link_libraries(${LIBRARY_M} PRIVATE jsoncpp_static base_m_static net_m_static timer_m_static logger_m_static)
