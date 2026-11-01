idf_component_register(
    SRCS "app_main.c"
    INCLUDE_DIRS "."
    REQUIRES charger epd gfx ui model wifi weather calendar settings todo album
)
