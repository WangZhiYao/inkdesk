#include "weather_gzip.h"

#include <string.h>
#include <limits.h>
#include "zlib.h"

#define WEATHER_GZIP_INPUT_MAX (16u * 1024u)

esp_err_t weather_gzip_decompress(const uint8_t *input, size_t input_size, char *output,
                                  size_t output_capacity, size_t *output_size)
{
    if (!input || !output || !output_size || input_size == 0 || output_capacity < 2) {
        return ESP_ERR_INVALID_ARG;
    }
    *output_size = 0;
    if (input_size > WEATHER_GZIP_INPUT_MAX || input_size > UINT_MAX ||
        output_capacity - 1 > UINT_MAX) {
        return ESP_ERR_INVALID_SIZE;
    }

    z_stream stream = {0};
    stream.next_in = (Bytef *)input;
    stream.avail_in = (uInt)input_size;
    stream.next_out = (Bytef *)output;
    stream.avail_out = (uInt)(output_capacity - 1);
    if (inflateInit2(&stream, MAX_WBITS + 16) != Z_OK) return ESP_FAIL;

    int result = inflate(&stream, Z_FINISH);
    if (result == Z_STREAM_END && stream.avail_in == 0) {
        *output_size = (size_t)stream.total_out;
        output[*output_size] = '\0';
    }
    int end_result = inflateEnd(&stream);
    if (result != Z_STREAM_END || stream.avail_in != 0 || end_result != Z_OK) {
        *output_size = 0;
        output[0] = '\0';
        return result == Z_BUF_ERROR || stream.avail_out == 0 ? ESP_ERR_INVALID_SIZE
                                                              : ESP_ERR_INVALID_RESPONSE;
    }
    return ESP_OK;
}
