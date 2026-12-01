# The starter: the small program that a game installed with versions beside each
# other (Managed/Updates, InstallLayout) is started with. It uses no engine code
# and no library beyond the C++ standard library, so it starts where the game's
# own libraries cannot, and it is never part of what an update replaces while it
# runs.
add_library(StarterCore STATIC
    Source/ChildProcess.h
    Source/Install.cpp
    Source/Install.h
    Source/StartConfig.cpp
    Source/StartConfig.h
    Source/Starter.cpp
    Source/Starter.h)
if(WIN32)
    target_sources(StarterCore PRIVATE Source/ChildProcessWindows.cpp)
    target_compile_definitions(StarterCore PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
else()
    target_sources(StarterCore PRIVATE Source/ChildProcessPosix.cpp)
endif()
target_include_directories(StarterCore PUBLIC Source)
target_compile_features(StarterCore PUBLIC cxx_std_20)

add_executable(Starter WIN32 Source/main.cpp)
target_link_libraries(Starter PRIVATE StarterCore)
# Nothing but the C library is needed beside it.
if(MSVC)
    set_property(TARGET StarterCore Starter PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
elseif(UNIX AND NOT APPLE)
    target_link_options(Starter PRIVATE -static-libstdc++ -static-libgcc $<$<CONFIG:Release>:-s>)
endif()
ge_set_output_app(Starter "Starter")

if(BUILD_TESTING)
    find_package(GTest REQUIRED)
    add_executable(StarterTestProgram Tests/StarterTestProgram.cpp)
    target_compile_features(StarterTestProgram PRIVATE cxx_std_20)
    ge_set_output_tests(StarterTestProgram)

    add_executable(StarterTests Tests/StarterTests.cpp)
    target_link_libraries(StarterTests PRIVATE StarterCore GTest::gtest GTest::gtest_main)
    target_compile_definitions(StarterTests PRIVATE
        STARTER_TEST_PROGRAM="$<TARGET_FILE:StarterTestProgram>"
        STARTER_PROGRAM="$<TARGET_FILE:Starter>")
    add_dependencies(StarterTests StarterTestProgram Starter)
    ge_set_output_tests(StarterTests)
    ge_stage_runtime_dependencies(StarterTests)
    add_test(NAME StarterTests COMMAND $<TARGET_FILE:StarterTests>)
endif()
