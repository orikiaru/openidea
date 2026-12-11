cmake_minimum_required(VERSION 2.6)

set(LIBNAME timer)
set(_TEST FALSE)
set(LIBRARY ${LIBNAME}_static)
set(LIBRARY_M ${LIBNAME}_m_static)

set(LIBSRC 	
	src/oi_timer.cpp
	src/oi_timer_level.cpp
	src/oi_timer_manager.cpp
	src/oi_timer_helper.cpp
	)

add_library(${LIBRARY} STATIC ${LIBSRC})
add_library(${LIBRARY_M} STATIC ${LIBSRC})

target_include_directories(${LIBRARY} PUBLIC inc ../net/inc)
target_include_directories(${LIBRARY_M} PUBLIC inc ../net/inc)

target_include_directories(${LIBRARY} SYSTEM PRIVATE ../3rd/date)
target_include_directories(${LIBRARY_M} SYSTEM PRIVATE ../3rd/date)

target_compile_options(${LIBRARY} PUBLIC ${_CXX_OPTION_})
target_compile_options(${LIBRARY_M} PUBLIC ${_CXX_OPTION_})

target_compile_definitions(${LIBRARY} PUBLIC _SINGLE_THREAD_)

target_link_libraries(${LIBRARY} PRIVATE base_static net_static)
target_link_libraries(${LIBRARY_M} PRIVATE base_m_static net_m_static)
