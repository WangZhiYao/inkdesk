cmake_minimum_required(VERSION 3.16)
project(inkdesk_host_tests C)

# 主机端单测: 只编译与硬件无关的纯逻辑, 不依赖 ESP-IDF
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(WARN_FLAGS -Wall -Wextra -Werror)

enable_testing()

add_executable(test_web_util test_web_util.c)
target_include_directories(test_web_util PRIVATE ${ROOT}/components/wifi/include)
target_compile_options(test_web_util PRIVATE ${WARN_FLAGS})

add_executable(test_qweather_config
    test_qweather_config.c
    ${ROOT}/components/weather/qweather/qweather_config.c)
target_include_directories(test_qweather_config PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${ROOT}/components/weather/include
    ${ROOT}/components/weather/qweather)
target_compile_options(test_qweather_config PRIVATE ${WARN_FLAGS})

# JSON 解析: 编译 managed_components 里的 cJSON (纯 C, 无 IDF 依赖)。
# managed_components 不入库, 由 idf.py build/reconfigure 从组件仓库拉取;
# 未拉取时跳过该目标, 其余单测不受影响。
if(EXISTS "${ROOT}/managed_components/espressif__cjson/cJSON/cJSON.c")
    add_executable(test_qweather_parse
        test_qweather_parse.c
        ${ROOT}/components/weather/qweather/qweather_parse.c
        ${ROOT}/managed_components/espressif__cjson/cJSON/cJSON.c)
    target_include_directories(test_qweather_parse PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${ROOT}/components/weather/include
        ${ROOT}/components/weather/qweather
        ${ROOT}/managed_components/espressif__cjson/cJSON)
    target_compile_options(test_qweather_parse PRIVATE ${WARN_FLAGS} -Wno-switch)
    target_link_libraries(test_qweather_parse PRIVATE m)
else()
    message(STATUS "cJSON 未拉取 (managed_components/), 跳过 test_qweather_parse")
endif()

add_executable(render_page
    render_page.c
    ${ROOT}/components/gfx/canvas.c
    ${ROOT}/components/gfx/font.c
    ${ROOT}/components/qr/qr.c
    ${ROOT}/components/ui/page_today.c
    ${ROOT}/components/ui/page_wx.c
    ${ROOT}/components/ui/page_album.c
    ${ROOT}/components/ui/ui_util.c
    ${ROOT}/components/calendar/calendar.c
    ${ROOT}/components/album/album.c
    ${ROOT}/components/album/album_fs.c
    ${ROOT}/models/e1001/layout.c)
target_include_directories(render_page PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${ROOT}/components/gfx/include
    ${ROOT}/components/qr/include
    ${ROOT}/components/ui/include
    ${ROOT}/components/todo/include
    ${ROOT}/components/weather/include
    ${ROOT}/components/calendar/include
    ${ROOT}/components/album/include
    ${ROOT}/components/charger/include
    ${ROOT}/models/e1001)
target_compile_definitions(render_page PRIVATE INKDESK_HOST_RENDER)
target_compile_options(render_page PRIVATE ${WARN_FLAGS})
target_link_libraries(render_page PRIVATE m)

add_executable(test_calendar
    test_calendar.c
    ${ROOT}/components/calendar/calendar.c)
target_include_directories(test_calendar PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${ROOT}/components/calendar/include)
target_compile_options(test_calendar PRIVATE ${WARN_FLAGS})
target_link_libraries(test_calendar PRIVATE m)

add_executable(test_schedule
    test_schedule.c
    ${ROOT}/components/settings/schedule.c)
target_include_directories(test_schedule PRIVATE ${ROOT}/components/settings/include)
target_compile_options(test_schedule PRIVATE ${WARN_FLAGS})

add_executable(test_todo
    test_todo.c
    ${ROOT}/components/todo/todo.c)
target_include_directories(test_todo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${ROOT}/components/todo/include)
target_compile_options(test_todo PRIVATE ${WARN_FLAGS})

add_executable(test_album
    test_album.c
    ${ROOT}/components/album/album.c
    ${ROOT}/components/album/album_fs.c)
target_include_directories(test_album PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${ROOT}/components/album/include)
target_compile_options(test_album PRIVATE ${WARN_FLAGS})

add_executable(test_qr
    test_qr.c
    ${ROOT}/components/qr/qr.c)
target_include_directories(test_qr PRIVATE ${ROOT}/components/qr/include)
target_compile_options(test_qr PRIVATE ${WARN_FLAGS})

add_executable(test_charger
    test_charger.c
    ${ROOT}/components/charger/charger_regs.c)
target_include_directories(test_charger PRIVATE ${ROOT}/components/charger/include)
target_compile_options(test_charger PRIVATE ${WARN_FLAGS})

add_test(NAME calendar COMMAND test_calendar)
add_test(NAME web_util COMMAND test_web_util)
add_test(NAME qweather_config COMMAND test_qweather_config)
add_test(NAME qweather_parse COMMAND test_qweather_parse)
add_test(NAME schedule COMMAND test_schedule)
add_test(NAME todo COMMAND test_todo)
add_test(NAME album COMMAND test_album)
add_test(NAME qr COMMAND test_qr)
add_test(NAME charger COMMAND test_charger)
