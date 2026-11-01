#include "weather.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static bool host_valid(const char *host)
{
    if (!host || !host[0] || strlen(host) >= 64 || host[0] == '.' || host[0] == '-') return false;
    size_t label_len = 0;
    char previous = 0;
    for (const unsigned char *p = (const unsigned char *)host; *p; ++p) {
        if (*p == '.') {
            if (label_len == 0 || previous == '-') return false;
            label_len = 0;
        } else if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
                   (*p >= '0' && *p <= '9') || *p == '-') {
            if (label_len == 0 && *p == '-') return false;
            label_len++;
            if (label_len > 63) return false;
        } else {
            return false;
        }
        previous = (char)*p;
    }
    return label_len != 0 && previous != '-';
}

static bool coordinate_valid(const char *text, float min, float max)
{
    if (!text || !text[0]) return false;
    bool has_digit = false;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (*p >= '0' && *p <= '9')
            has_digit = true;
        else if (*p != '+' && *p != '-' && *p != '.' && *p != 'e' && *p != 'E')
            return false;
    }
    if (!has_digit) return false;
    char *end = NULL;
    float value = strtof(text, &end);
    return end != text && *end == '\0' && isfinite(value) && value >= min && value <= max;
}

bool qw_config_valid(const weather_cfg_t *cfg)
{
    if (!cfg || !host_valid(cfg->api_host) || !cfg->api_key[0] ||
        !coordinate_valid(cfg->latitude, -90.0f, 90.0f) ||
        !coordinate_valid(cfg->longitude, -180.0f, 180.0f))
        return false;
    for (const unsigned char *p = (const unsigned char *)cfg->api_key; *p; ++p) {
        if (*p < 0x21 || *p > 0x7e) return false;
    }
    return true;
}
