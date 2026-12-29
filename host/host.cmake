# Sunshine's build includes this last. It adds our part of the host.
target_include_directories(sunshine PRIVATE "${CMAKE_SOURCE_DIR}")
target_sources(sunshine PRIVATE chubby/admission.cpp chubby/encoder.cpp chubby/graphics.cpp chubby/pointer.cpp core/encoder_choice.cpp core/network.cpp core/pointer.cpp)
target_link_libraries(sunshine pdh)
target_compile_definitions(sunshine PRIVATE CHUBBY_HOUSEHOLD)
# Our host has no web page and never asks the router for anything.
get_target_property(files sunshine SOURCES)
list(FILTER files EXCLUDE REGEX "/src/(confighttp|upnp)\\.cpp$")
set_target_properties(sunshine PROPERTIES SOURCES "${files}")
get_target_property(names sunshine_rc_object COMPILE_DEFINITIONS)
list(TRANSFORM names REPLACE "^PROJECT_NAME=.*" "PROJECT_NAME=ChubbyHost")
set_target_properties(sunshine_rc_object PROPERTIES COMPILE_DEFINITIONS "${names}")
