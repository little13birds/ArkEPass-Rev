
set(SRC_LIST
    langstat.cpp
)

if(WIN32)
    add_definitions(-DWIN32 -D_CONSOLE)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -mconsole")
endif(WIN32)

add_executable(langstat ${SRC_LIST})
target_link_libraries(langstat PUBLIC ${PUBLIC_LINK_LIBRARIES} PRIVATE crengine-ng)
