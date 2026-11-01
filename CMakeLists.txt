cmake_minimum_required(VERSION 3.16)

# 目标芯片固定为 ESP32-S3 (不固定会退回默认 esp32 配置, ADC/PSRAM 等报错)
set(IDF_TARGET "esp32s3" CACHE STRING "Target chip")

# 目标机型: 对应 models/<name>/ 目录。
# 用法: idf.py -DINKDESK_MODEL=e1001 build
set(INKDESK_MODEL "e1001" CACHE STRING "Target model directory under models/")

if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/models/${INKDESK_MODEL}/panel.c")
    message(FATAL_ERROR
        "未知机型 '${INKDESK_MODEL}': 缺少 models/${INKDESK_MODEL}/panel.c\n"
        "可用机型见 models/ 目录。")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(inkdesk)
