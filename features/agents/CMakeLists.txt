chubby_feature(Agents Agents.cpp Guest.cpp Connect.cpp Tools.cpp Tasks.cpp Screen.cpp)
# The agent starts it and talks to it through its console.
set_target_properties(Agents PROPERTIES WIN32_EXECUTABLE OFF)
target_link_libraries(Agents PRIVATE chubby_icon feature_io user32 gdi32 advapi32 shell32 shlwapi ole32 oleaut32 windowscodecs crypt32 dwmapi)
add_executable(files-test ../../tests/features/files.cpp)
chubby_program(files-test)
target_link_libraries(files-test PRIVATE feature_io advapi32)
add_test(NAME files COMMAND files-test)
