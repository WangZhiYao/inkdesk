idf_component_register(
    SRCS "canvas.c" "font.c"
    INCLUDE_DIRS "include"
)

# 点阵字库: tools/fontgen/gen_font.py 生成, 编译进 .rodata
target_add_binary_data(${COMPONENT_LIB} "fonts/font_cjk.bin" BINARY)
