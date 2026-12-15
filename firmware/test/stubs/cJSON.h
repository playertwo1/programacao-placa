#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct cJSON {
    struct cJSON *next;
    int valueint;
    double valuedouble;
    char *valuestring;
} cJSON;

cJSON *cJSON_Parse(const char *value);
void cJSON_Delete(cJSON *item);
cJSON *cJSON_CreateObject(void);
cJSON *cJSON_GetObjectItem(const cJSON *object, const char *string);
const char *cJSON_GetStringValue(const cJSON *item);
bool cJSON_IsBool(const cJSON *item);
bool cJSON_IsTrue(const cJSON *item);
bool cJSON_IsNumber(const cJSON *item);
cJSON *cJSON_AddStringToObject(cJSON *object, const char *name, const char *string);
cJSON *cJSON_AddNumberToObject(cJSON *object, const char *name, double number);
bool cJSON_AddItemToObject(cJSON *object, const char *string, cJSON *item);
char *cJSON_PrintUnformatted(const cJSON *item);

#define cJSON_ArrayForEach(element, array) \
    for ((element) = ((array) != NULL) ? (array)->next : NULL; (element) != NULL; (element) = (element)->next)
