
set(SRC_LIST
    main.cpp
)

if(WIN32)
    add_definitions(-DWIN32 -D_CONSOLE)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -mconsole")
endif(WIN32)

add_executable(zip-test ${SRC_LIST})
target_link_libraries(zip-test PUBLIC ${PUBLIC_LINK_LIBRARIES} PRIVATE crengine-ng)
