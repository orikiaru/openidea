cmake_minimum_required(VERSION 2.6)

set(LIBNAME http)
set(LIBRARY ${LIBNAME}_static)
set(LIBRARY_M ${LIBNAME}_m_static)

set(LIBSRC
	src/oi_http.cpp
	src/oi_http_status.cpp
	src/oi_http_cookie.cpp
	src/oi_http_form.cpp
	src/oi_http_json.cpp
	src/oi_http_server.cpp
	src/oi_http_middleware.cpp
	src/oi_websocket_session.cpp
	)

add_library(${LIBRARY} STATIC ${LIBSRC})
add_library(${LIBRARY_M} STATIC ${LIBSRC})

target_include_directories(${LIBRARY} PUBLIC inc)
target_include_directories(${LIBRARY_M} PUBLIC inc)

target_compile_options(${LIBRARY} PUBLIC ${_CXX_OPTION_})
target_compile_options(${LIBRARY_M} PUBLIC ${_CXX_OPTION_})

target_compile_definitions(${LIBRARY} PUBLIC _SINGLE_THREAD_)

if(TARGET oi_sdk_ssl)
	set(oi_http_crypto oi_sdk_ssl)
else()
	find_package(OpenSSL REQUIRED COMPONENTS Crypto)
	set(oi_http_crypto OpenSSL::Crypto)
endif()
target_link_libraries(${LIBRARY} PUBLIC uv_a jsoncpp_static proto_static redis_static PRIVATE tls_static oi_wslay ${oi_http_crypto})
target_link_libraries(${LIBRARY_M} PUBLIC uv_a jsoncpp_static proto_m_static redis_m_static PRIVATE tls_m_static oi_wslay ${oi_http_crypto})
if(WIN32)
	target_link_libraries(${LIBRARY} PUBLIC ws2_32)
	target_link_libraries(${LIBRARY_M} PUBLIC ws2_32)
endif()
