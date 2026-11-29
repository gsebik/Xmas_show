#ifndef JSON_H
#define JSON_H

#include <stddef.h>

// Minimal JSON reader: enough for the rig patch and the frame manifest.
// Objects, arrays, strings, numbers, booleans and null. No streaming and no
// comments. The caller frees the tree with json_free().

typedef enum {
    JSON_NULL,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
} JsonType;

typedef struct JsonValue JsonValue;

struct JsonValue {
    JsonType type;
    double   number;
    int      boolean;
    char    *string;

    JsonValue **items;     // array
    int         count;

    char      **keys;      // object
    JsonValue **values;
    int         members;
};

// Parse a NUL-terminated UTF-8 document. Returns NULL on a syntax error; the
// error message (if err is non-NULL) says where the parse failed.
JsonValue *json_parse(const char *text, char *err, size_t errlen);

void json_free(JsonValue *v);

// Object lookup. Returns NULL when not found or when v is not an object.
JsonValue *json_get(const JsonValue *v, const char *key);
const char *json_get_string(const JsonValue *v, const char *key);
double      json_get_number(const JsonValue *v, const char *key, double fallback);
int         json_get_int(const JsonValue *v, const char *key, int fallback);
int         json_get_bool(const JsonValue *v, const char *key, int fallback);

#endif
