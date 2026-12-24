
set(SRC_LIST
    langstat.cpp
)

if(WIN32)
    add_definitions(-DWIN32 -D_CONSOLE)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -mconsole")
endif(WIN32)

add_executable(langstat2 ${SRC_LIST})
target_link_libraries(langstat2 PUBLIC ${PUBLIC_LINK_LIBRARIES} PRIVATE crengine-ng)
