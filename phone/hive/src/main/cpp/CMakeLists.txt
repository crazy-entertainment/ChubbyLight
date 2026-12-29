cmake_minimum_required(VERSION 3.22)
project(Chubby CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(core "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../core")
file(COPY "${JSON_DIR}" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/include")
set(openssl "${ENGINE}/app/src/main/jni/moonlight-core/openssl")

add_library(chubby SHARED hive.cpp ${core}/web_card.cpp ${core}/household.cpp ${core}/identity.cpp ${core}/management.cpp ${core}/session_policy.cpp)
target_include_directories(chubby PRIVATE ${core})
target_include_directories(chubby SYSTEM PRIVATE "${openssl}/include" "${CMAKE_CURRENT_BINARY_DIR}/include")
target_link_libraries(chubby PRIVATE "${openssl}/${ANDROID_ABI}/libcrypto.a")
# Only what Java calls is visible from outside.
target_link_options(chubby PRIVATE -Wl,--exclude-libs,ALL -Wl,--gc-sections)
