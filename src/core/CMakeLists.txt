add_library(ac_core STATIC
    "${PROJECT_SOURCE_DIR}/src/core/json/ac_json_value.h"
    "${PROJECT_SOURCE_DIR}/src/core/json/ac_json_value.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/json/ac_json_parse.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/json/ac_json_write.cpp"
)
target_include_directories(ac_core PUBLIC ${PROJECT_SOURCE_DIR})
target_link_libraries(ac_core PUBLIC Qt::Core)
