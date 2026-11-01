idf_component_register(
    SRCS "album.c" "album_fs.c" "album_nvs.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES nvs_flash
)
