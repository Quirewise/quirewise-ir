#include "text_internal.h"

#include "quirewise/ir/text.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static QwirStatus txt_txn_error_at(TextParser *parser, const TextToken *token, QwirStatus status)
{
    QwirObjectId object = parser->context->diagnostic.object;
    QwirValueId value = parser->context->diagnostic.value;
    char message[QWIR_DIAG_CAPACITY];
    message[0] = '\0';
    if (parser->context->diagnostic.message != NULL) {
        (void)snprintf(message, sizeof(message), "%s", parser->context->diagnostic.message);
    }
    return qwir__diag_ex(parser->context, status, token->start, token->line, token->column,
                         object, value, "%s", message);
}

static QwirStatus txt_expect(TextParser *parser, TextTokenKind kind, const char *description,
                             const TextToken **out_token)
{
    const TextToken *token = txt_current(parser);
    if (token->kind != kind) {
        return qwir__text_error_at(parser, token, QWIR_E_SYNTAX, "expected %s", description);
    }
    txt_advance(parser);
    if (out_token != NULL) {
        *out_token = token;
    }
    return QWIR_OK;
}

static QwirStatus txt_expect_word(TextParser *parser, const char *word, const TextToken **out_token)
{
    const TextToken *token = txt_current(parser);
    if (!txt_token_is(parser, token, word)) {
        return qwir__text_error_at(parser, token, QWIR_E_SYNTAX, "expected '%s'", word);
    }
    txt_advance(parser);
    if (out_token != NULL) {
        *out_token = token;
    }
    return QWIR_OK;
}

static QwirStatus txt_copy_token(TextParser *parser, const TextToken *token, char *destination,
                                 size_t capacity, size_t *out_size)
{
    if (token->length == 0 || token->length >= capacity) {
        return qwir__text_error_at(parser, token, QWIR_E_LIMIT,
                            "identifier is empty or exceeds %zu bytes", capacity - 1);
    }
    memcpy(destination, parser->input + token->start, token->length);
    destination[token->length] = '\0';
    if (out_size != NULL) {
        *out_size = token->length;
    }
    return QWIR_OK;
}

static QwirStatus txt_parse_dotted_at(TextParser *parser, uint32_t *position,
                                      uint32_t minimum_parts, char *buffer, size_t capacity,
                                      size_t *out_length)
{
    size_t length = 0;
    uint32_t parts = 0;

    for (;;) {
        const TextToken *token;
        if (*position >= parser->token_count) {
            return qwir__text_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                                "unexpected end of input in dotted identifier");
        }
        token = &parser->tokens[*position];
        if (token->kind != TT_IDENT) {
            return qwir__text_error_at(parser, token, QWIR_E_SYNTAX,
                                "expected identifier in dotted name");
        }
        if (token->length >= capacity - length) {
            return qwir__text_error_at(parser, token, QWIR_E_LIMIT,
                                "dotted identifier exceeds %zu bytes", capacity - 1);
        }
        memcpy(buffer + length, parser->input + token->start, token->length);
        length += token->length;
        parts++;
        (*position)++;
        if (*position < parser->token_count &&
            parser->tokens[*position].kind == TT_DOT) {
            if (length + 1 >= capacity) {
                return qwir__text_error_at(parser, token, QWIR_E_LIMIT,
                                    "dotted identifier exceeds %zu bytes", capacity - 1);
            }
            (*position)++;
            buffer[length++] = '.';
            continue;
        }
        break;
    }
    buffer[length] = '\0';
    if (parts < minimum_parts) {
        return qwir__text_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                            "dotted identifier needs at least %u part(s)", minimum_parts);
    }
    if (out_length != NULL) {
        *out_length = length;
    }
    return QWIR_OK;
}

static QwirStatus txt_parse_unsigned(TextParser *parser, const TextToken *token,
                                     uint64_t *out_value)
{
    uint64_t value = 0;
    size_t index;
    if (token->kind != TT_NUMBER || token->length == 0) {
        return qwir__text_error_at(parser, token, QWIR_E_SYNTAX, "expected an unsigned integer");
    }
    for (index = 0; index < token->length; index++) {
        unsigned char character = (unsigned char)parser->input[token->start + index];
        uint64_t digit;
        if (character < '0' || character > '9') {
            return qwir__text_error_at(parser, token, QWIR_E_SYNTAX, "expected an unsigned integer");
        }
        digit = (uint64_t)(character - '0');
        if (value > (UINT64_MAX - digit) / UINT64_C(10)) {
            return qwir__text_error_at(parser, token, QWIR_E_OVERFLOW,
                                "unsigned integer does not fit in 64 bits");
        }
        value = value * UINT64_C(10) + digit;
    }
    *out_value = value;
    return QWIR_OK;
}

static QwirStatus txt_parse_type_at(TextParser *parser, uint32_t *position, QwirTypeId *out_type)
{
    const TextToken *first;
    const TextToken *next;
    char namespace_buffer[256];
    char name_buffer[256];
    size_t namespace_length = 0;
    size_t name_length = 0;
    int builtin;
    uint64_t version;
    const QwirTypeRecord *record;

    if (*position >= parser->token_count) {
        return qwir__text_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                            "unexpected end of input in type reference");
    }
    first = &parser->tokens[*position];
    next = *position + 1 < parser->token_count ? &parser->tokens[*position + 1] : txt_peek(parser, 0);
    if (first->kind == TT_IDENT && next->kind != TT_DOT && next->kind != TT_COLON) {
        if (txt_copy_token(parser, first, name_buffer, sizeof(name_buffer), NULL) != QWIR_OK) {
            return parser->context->diagnostic.code;
        }
        builtin = qwir__builtin_from_name(name_buffer, strlen(name_buffer));
        if (builtin == 0) {
            return qwir__text_error_at(parser, first, QWIR_E_TYPE_MISMATCH,
                                "unknown builtin type '%s'", name_buffer);
        }
        (*position)++;
        *out_type = (QwirTypeId)builtin;
        return QWIR_OK;
    }
    if (first->kind != TT_IDENT) {
        return qwir__text_error_at(parser, first, QWIR_E_SYNTAX, "expected a type reference");
    }
    if (txt_parse_dotted_at(parser, position, 1, namespace_buffer, sizeof(namespace_buffer),
                            &namespace_length) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    if (*position >= parser->token_count ||
        parser->tokens[*position].kind != TT_COLON) {
        return qwir__text_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                            "expected ':' in custom type reference");
    }
    (*position)++;
    if (*position >= parser->token_count ||
        parser->tokens[*position].kind != TT_IDENT) {
        return qwir__text_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                            "expected type name after ':'");
    }
    if (txt_copy_token(parser, &parser->tokens[*position], name_buffer, sizeof(name_buffer),
                       &name_length) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    (*position)++;
    if (*position >= parser->token_count ||
        parser->tokens[*position].kind != TT_AT) {
        return qwir__text_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                            "expected '@version' after type name");
    }
    (*position)++;
    if (*position >= parser->token_count ||
        parser->tokens[*position].kind != TT_NUMBER) {
        return qwir__text_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                            "expected numeric type version");
    }
    if (txt_parse_unsigned(parser, &parser->tokens[*position], &version) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    (*position)++;
    if (version == 0 || version > UINT32_MAX) {
        return qwir__text_error_at(parser, first, QWIR_E_INVALID_ARGUMENT,
                            "type version must be between 1 and 4294967295");
    }
    record = qwir__type_by_key(parser->context, namespace_buffer, namespace_length, name_buffer,
                               name_length, (uint32_t)version);
    if (record == NULL) {
        return qwir__text_error_at(parser, first, QWIR_E_TYPE_MISMATCH,
                            "type %s:%s@%llu is not registered on this context", namespace_buffer,
                            name_buffer, (unsigned long long)version);
    }
    *out_type = record->id;
    return QWIR_OK;
}

static QwirStatus txt_parse_type(TextParser *parser, QwirTypeId *out_type)
{
    return txt_parse_type_at(parser, &parser->cursor, out_type);
}

static QwirStatus txt_parse_dotted(TextParser *parser, uint32_t minimum_parts, char *buffer,
                                   size_t capacity, size_t *out_length)
{
    return txt_parse_dotted_at(parser, &parser->cursor, minimum_parts, buffer, capacity,
                               out_length);
}

static QwirStatus txt_decode_string_token(TextParser *parser, const TextToken *token,
                                          char **out_data, size_t *out_size)
{
    const char *raw;
    char *data;
    size_t index;
    size_t written = 0;
    QwirStatus status;

    if (token->kind != TT_STRING) {
        return qwir__text_error_at(parser, token, QWIR_E_SYNTAX, "expected string literal");
    }
    raw = parser->input + token->start;
    data = (char *)qwir__alloc(parser->context, token->length + 1, &status);
    if (data == NULL) {
        return qwir__text_error_at(parser, token, status, "allocation failed while decoding string");
    }
    for (index = 0; index < token->length; index++) {
        unsigned char character = (unsigned char)raw[index];
        if (character != '\\') {
            data[written++] = (char)character;
            continue;
        }
        index++;
        character = (unsigned char)raw[index];
        switch (character) {
        case '"': data[written++] = '"'; break;
        case '\\': data[written++] = '\\'; break;
        case 'n': data[written++] = '\n'; break;
        case 'r': data[written++] = '\r'; break;
        case 't': data[written++] = '\t'; break;
        case '0': data[written++] = '\0'; break;
        case 'x': {
            unsigned int high = (unsigned int)(raw[index + 1] >= 'a'
                                                   ? raw[index + 1] - 'a' + 10
                                                   : raw[index + 1] >= 'A'
                                                         ? raw[index + 1] - 'A' + 10
                                                         : raw[index + 1] - '0');
            unsigned int low = (unsigned int)(raw[index + 2] >= 'a'
                                                  ? raw[index + 2] - 'a' + 10
                                                  : raw[index + 2] >= 'A'
                                                        ? raw[index + 2] - 'A' + 10
                                                        : raw[index + 2] - '0');
            data[written++] = (char)((high << 4) | low);
            index += 2;
            break;
        }
        default:
            qwir__free(parser->context, data);
            return qwir__text_error_at(parser, token, QWIR_E_SYNTAX, "unsupported string escape");
        }
    }
    data[written] = '\0';
    if (!qwir__utf8_valid((const uint8_t *)data, written)) {
        qwir__free(parser->context, data);
        return qwir__text_error_at(parser, token, QWIR_E_INVALID_UTF8,
                            "string literal is not valid UTF-8");
    }
    *out_data = data;
    *out_size = written;
    return QWIR_OK;
}

static int txt_hex_value(char character)
{
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f') {
        return character - 'a' + 10;
    }
    return character - 'A' + 10;
}

static QwirStatus txt_decode_hex_token(TextParser *parser, const TextToken *token,
                                       uint8_t **out_data, size_t *out_size)
{
    const char *raw;
    uint8_t *data = NULL;
    size_t index;
    size_t count = 0;
    int high = -1;
    QwirStatus status;

    if (token->kind != TT_STRING) {
        return qwir__text_error_at(parser, token, QWIR_E_SYNTAX, "expected quoted hex data");
    }
    raw = parser->input + token->start;
    if (token->length / 2 + 1 > 0) {
        data = (uint8_t *)qwir__alloc(parser->context, token->length / 2 + 1, &status);
        if (data == NULL) {
            return qwir__text_error_at(parser, token, status, "allocation failed while decoding hex");
        }
    }
    for (index = 0; index < token->length; index++) {
        char character = raw[index];
        if (character == ' ' || character == '\t' || character == '\r' || character == '\n') {
            continue;
        }
        if (!txt_hex_digit(character)) {
            if (data != NULL) {
                qwir__free(parser->context, data);
            }
            return qwir__text_error_at(parser, token, QWIR_E_SYNTAX,
                                "hex data contains a non-hex character");
        }
        if (high < 0) {
            high = txt_hex_value(character);
        } else {
            data[count++] = (uint8_t)((high << 4) | txt_hex_value(character));
            high = -1;
        }
    }
    if (high >= 0) {
        qwir__free(parser->context, data);
        return qwir__text_error_at(parser, token, QWIR_E_SYNTAX, "hex data has an odd number of digits");
    }
    if (count == 0) {
        qwir__free(parser->context, data);
        data = NULL;
    }
    *out_data = data;
    *out_size = count;
    return QWIR_OK;
}

static QwirStatus txt_parse_number_token(TextParser *parser, const TextToken *token,
                                         QwirValue *out_value)
{
    char buffer[128];
    char *end = NULL;
    double number;
    bool integer_syntax = true;
    size_t index;
    const char *suffix;

    if (token->length == 0 || token->length >= sizeof(buffer)) {
        return qwir__text_error_at(parser, token, QWIR_E_LIMIT,
                            "numeric literal is empty or too long");
    }
    memcpy(buffer, parser->input + token->start, token->length);
    buffer[token->length] = '\0';
    errno = 0;
    number = strtod(buffer, &end);
    if (end == buffer) {
        return qwir__text_error_at(parser, token, QWIR_E_SYNTAX, "invalid numeric literal");
    }
    for (index = 0; index < token->length; index++) {
        char character = buffer[index];
        if (index == 0 && character == '-') {
            continue;
        }
        if (character < '0' || character > '9') {
            integer_syntax = false;
            break;
        }
    }
    suffix = end;
    if (*suffix == '\0') {
        if (integer_syntax) {
            char *integer_end = NULL;
            long long integer;
            errno = 0;
            integer = strtoll(buffer, &integer_end, 10);
            if (errno == ERANGE || integer_end == NULL || *integer_end != '\0') {
                return qwir__text_error_at(parser, token, QWIR_E_OVERFLOW,
                                    "integer literal does not fit in 64 bits");
            }
            *out_value = qwir_value_int((int64_t)integer);
            return QWIR_OK;
        }
        if (!qwir__finite(number)) {
            return qwir__text_error_at(parser, token, QWIR_E_OVERFLOW,
                                "floating point literal is not finite");
        }
        *out_value = qwir_value_float(number);
        return QWIR_OK;
    }
    if (strcmp(suffix, "pt") == 0) {
        if (!qwir__finite(number)) {
            return qwir__text_error_at(parser, token, QWIR_E_OVERFLOW, "length literal is not finite");
        }
        *out_value = qwir_value_length(number);
    } else if (strcmp(suffix, "mm") == 0) {
        double points = number * 72.0 / 25.4;
        if (!qwir__finite(number) || !qwir__finite(points)) {
            return qwir__text_error_at(parser, token, QWIR_E_OVERFLOW, "length literal is not finite");
        }
        *out_value = qwir_value_length(points);
    } else if (strcmp(suffix, "px") == 0) {
        if (!qwir__finite(number)) {
            return qwir__text_error_at(parser, token, QWIR_E_OVERFLOW, "pixel literal is not finite");
        }
        *out_value = qwir_value_pixels(number);
    } else if (strcmp(suffix, "deg") == 0) {
        if (!qwir__finite(number)) {
            return qwir__text_error_at(parser, token, QWIR_E_OVERFLOW, "angle literal is not finite");
        }
        *out_value = qwir_value_angle(number);
    } else if (strcmp(suffix, "ms") == 0) {
        if (!qwir__finite(number)) {
            return qwir__text_error_at(parser, token, QWIR_E_OVERFLOW, "duration literal is not finite");
        }
        *out_value = qwir_value_duration(number);
    } else {
        return qwir__text_error_at(parser, token, QWIR_E_SYNTAX, "unknown numeric unit '%s'", suffix);
    }
    return QWIR_OK;
}

static bool txt_find_object(TextParser *parser, const char *module, const char *symbol,
                            size_t symbol_length, QwirObjectId *out_id, QwirTypeId *out_type)
{
    uint32_t index;
    for (index = 0; index < parser->transaction->state.object_count; index++) {
        const QwirObjectRecord *object = &parser->transaction->state.objects[index];
        if (object->symbol != NULL && strcmp(object->module, module) == 0 &&
            strlen(object->symbol) == symbol_length &&
            memcmp(object->symbol, symbol, symbol_length) == 0) {
            if (out_id != NULL) {
                *out_id = object->id;
            }
            if (out_type != NULL) {
                *out_type = object->type;
            }
            return true;
        }
    }
    return false;
}

static uint32_t txt_find_block(const TextParser *parser, const char *name, size_t length)
{
    uint32_t index;
    for (index = 0; index < parser->block_count; index++) {
        if (strlen(parser->blocks[index].name) == length &&
            memcmp(parser->blocks[index].name, name, length) == 0) {
            return index;
        }
    }
    return UINT32_MAX;
}

static uint32_t txt_find_module(const TextParser *parser, const char *name, size_t length)
{
    uint32_t index;
    for (index = 0; index < parser->module_count; index++) {
        if (strlen(parser->modules[index].name) == length &&
            memcmp(parser->modules[index].name, name, length) == 0) {
            return index;
        }
    }
    return UINT32_MAX;
}

static uint32_t txt_find_import(const TextModuleInfo *module, const char *alias, size_t length)
{
    uint32_t index;
    for (index = 0; index < module->import_count; index++) {
        if (strlen(module->imports[index].alias) == length &&
            memcmp(module->imports[index].alias, alias, length) == 0) {
            return index;
        }
    }
    return UINT32_MAX;
}

static bool txt_module_exports(const TextModuleInfo *module, const char *symbol, size_t length)
{
    uint32_t index;
    for (index = 0; index < module->export_count; index++) {
        if (strlen(module->exports[index]) == length &&
            memcmp(module->exports[index], symbol, length) == 0) {
            return true;
        }
    }
    return false;
}

static bool txt_module_has_op(const TextModuleInfo *module, const char *name, size_t length)
{
    uint32_t index;
    for (index = 0; index < module->op_count; index++) {
        if (strlen(module->ops[index].name) == length &&
            memcmp(module->ops[index].name, name, length) == 0) {
            return true;
        }
    }
    return false;
}

static const TextOpName *txt_find_op(const TextModuleInfo *module, const char *name, size_t length)
{
    uint32_t index;
    for (index = 0; index < module->op_count; index++) {
        if (strlen(module->ops[index].name) == length &&
            memcmp(module->ops[index].name, name, length) == 0) {
            return &module->ops[index];
        }
    }
    return NULL;
}

static QwirStatus txt_parse_object_ref(TextParser *parser, QwirObjectId *out_object,
                                       QwirTypeId *out_type)
{
    const TextToken *first = txt_current(parser);
    const TextToken *symbol_token = NULL;
    char alias[256];
    size_t alias_length = 0;
    size_t symbol_length;
    const char *symbol;
    TextModuleInfo *module;

    if (first->kind == TT_AT) {
        txt_advance(parser);
        if (txt_expect(parser, TT_IDENT, "identifier after '@'", &symbol_token) != QWIR_OK) {
            return parser->context->diagnostic.code;
        }
        module = &parser->modules[parser->current_module];
        symbol = parser->input + symbol_token->start;
        symbol_length = symbol_token->length;
        if (!txt_find_object(parser, module->name, symbol, symbol_length, out_object, out_type)) {
            char text[256];
            if (symbol_length < sizeof(text)) {
                memcpy(text, symbol, symbol_length);
                text[symbol_length] = '\0';
                return qwir__text_error_at(parser, symbol_token, QWIR_E_NOT_FOUND,
                                    "local object @%s is not declared in module %s", text,
                                    module->name);
            }
            return qwir__text_error_at(parser, symbol_token, QWIR_E_NOT_FOUND,
                                "local object is not declared in this module");
        }
        return QWIR_OK;
    }
    if (first->kind == TT_IDENT && txt_peek(parser, 1)->kind == TT_COLON &&
        txt_peek(parser, 2)->kind == TT_AT) {
        uint32_t import_index;
        uint32_t target_index;
        const TextModuleInfo *target_module;
        if (txt_copy_token(parser, first, alias, sizeof(alias), &alias_length) != QWIR_OK) {
            return parser->context->diagnostic.code;
        }
        txt_advance(parser);
        if (txt_expect(parser, TT_COLON, "':'", NULL) != QWIR_OK ||
            txt_expect(parser, TT_AT, "'@'", NULL) != QWIR_OK ||
            txt_expect(parser, TT_IDENT, "imported object identifier", &symbol_token) != QWIR_OK) {
            return parser->context->diagnostic.code;
        }
        module = &parser->modules[parser->current_module];
        import_index = txt_find_import(module, alias, alias_length);
        if (import_index == UINT32_MAX) {
            return qwir__text_error_at(parser, first, QWIR_E_NOT_FOUND,
                                "import alias '%s' is not declared before use", alias);
        }
        target_index = module->imports[import_index].module_index;
        target_module = &parser->modules[target_index];
        symbol = parser->input + symbol_token->start;
        symbol_length = symbol_token->length;
        if (!txt_module_exports(target_module, symbol, symbol_length)) {
            return qwir__text_error_at(parser, symbol_token, QWIR_E_NOT_FOUND,
                                "module %s does not export this symbol through alias '%s'",
                                target_module->name, alias);
        }
        if (!txt_find_object(parser, target_module->name, symbol, symbol_length, out_object,
                             out_type)) {
            return qwir__text_error_at(parser, symbol_token, QWIR_E_NOT_FOUND,
                                "imported symbol is not declared in module %s",
                                target_module->name);
        }
        return QWIR_OK;
    }
    return qwir__text_error_at(parser, first, QWIR_E_SYNTAX, "expected an object reference");
}

static QwirStatus txt_parse_value(TextParser *parser, QwirValue *out_value)
{
    const TextToken *first = txt_current(parser);
    const TextToken *token = NULL;
    memset(out_value, 0, sizeof(*out_value));

    switch (first->kind) {
    case TT_STRING: {
        char *data = NULL;
        size_t size = 0;
        QwirStatus status = txt_decode_string_token(parser, first, &data, &size);
        if (status != QWIR_OK) {
            return status;
        }
        txt_advance(parser);
        *out_value = qwir_value_string(data, size);
        return QWIR_OK;
    }
    case TT_NUMBER:
        txt_advance(parser);
        return txt_parse_number_token(parser, first, out_value);
    case TT_AT: {
        QwirObjectId object;
        QwirTypeId type;
        QwirStatus status = txt_parse_object_ref(parser, &object, &type);
        if (status != QWIR_OK) {
            return status;
        }
        *out_value = qwir_value_object_ref(type, object);
        return QWIR_OK;
    }
    case TT_PERCENT: {
        char name[256];
        size_t name_length = 0;
        const QwirOperationRecord *operation;
        const TextOpName *op_name;
        TextModuleInfo *module = &parser->modules[parser->current_module];
        txt_advance(parser);
        if (txt_expect(parser, TT_IDENT, "value name after '%'", &token) != QWIR_OK) {
            return parser->context->diagnostic.code;
        }
        if (txt_copy_token(parser, token, name, sizeof(name), &name_length) != QWIR_OK) {
            return parser->context->diagnostic.code;
        }
        if (parser->pending_operation) {
            const TextToken *pending = &parser->tokens[parser->pending_name_index];
            if (pending->length == token->length &&
                memcmp(parser->input + pending->start, name, name_length) == 0) {
                return qwir__text_error_at(parser, token, QWIR_E_CYCLE,
                                    "operation %%%s depends on itself", name);
            }
        }
        op_name = txt_find_op(module, name, name_length);
        if (op_name == NULL) {
            return qwir__text_error_at(parser, token, QWIR_E_NOT_FOUND,
                                "operation value %%%s is used before its definition", name);
        }
        operation = qwir__operation_find(&parser->transaction->state, op_name->value, NULL);
        if (operation == NULL) {
            return qwir__text_error_at(parser, token, QWIR_E_NOT_FOUND,
                                "operation value %%%s is missing", name);
        }
        *out_value = qwir_value_value_ref(operation->result_type, operation->id);
        return QWIR_OK;
    }
    case TT_DOLLAR: {
        char name[256];
        size_t name_length = 0;
        uint32_t block_index;
        uint64_t offset = 0;
        uint64_t length;
        TextBlockDecl block;
        txt_advance(parser);
        if (txt_expect(parser, TT_IDENT, "block name after '$'", &token) != QWIR_OK) {
            return parser->context->diagnostic.code;
        }
        if (txt_copy_token(parser, token, name, sizeof(name), &name_length) != QWIR_OK) {
            return parser->context->diagnostic.code;
        }
        block_index = txt_find_block(parser, name, name_length);
        if (block_index == UINT32_MAX) {
            return qwir__text_error_at(parser, token, QWIR_E_NOT_FOUND, "block $%s is not declared",
                                name);
        }
        block = parser->blocks[block_index];
        length = block.size;
        if (txt_current(parser)->kind == TT_LBRACKET) {
            txt_advance(parser);
            if (txt_current(parser)->kind != TT_NUMBER) {
                return qwir__text_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                                    "expected unsigned block offset");
            }
            token = txt_advance(parser);
            if (txt_parse_unsigned(parser, token, &offset) != QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            if (txt_expect(parser, TT_COMMA, "',' between block offset and length", NULL) !=
                QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            if (txt_current(parser)->kind != TT_NUMBER) {
                return qwir__text_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                                    "expected unsigned block length");
            }
            token = txt_advance(parser);
            if (txt_parse_unsigned(parser, token, &length) != QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            if (txt_expect(parser, TT_RBRACKET, "']' after block range", NULL) != QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            if (offset > block.size || length > block.size - offset) {
                return qwir__text_error_at(parser, token, QWIR_E_DANGLING,
                                    "block range is outside block of %llu bytes",
                                    (unsigned long long)block.size);
            }
        }
        *out_value = qwir_value_block_ref(block.type, block.id, offset, length);
        return QWIR_OK;
    }
    case TT_IDENT:
        if (txt_peek(parser, 1)->kind == TT_COLON && txt_peek(parser, 2)->kind == TT_AT) {
            QwirObjectId object;
            QwirTypeId type;
            QwirStatus status = txt_parse_object_ref(parser, &object, &type);
            if (status != QWIR_OK) {
                return status;
            }
            *out_value = qwir_value_object_ref(type, object);
            return QWIR_OK;
        }
        if (txt_token_is(parser, first, "true") || txt_token_is(parser, first, "false")) {
            txt_advance(parser);
            *out_value = qwir_value_bool(txt_token_is(parser, first, "true"));
            return QWIR_OK;
        }
        if (txt_token_is(parser, first, "hex")) {
            uint8_t *data = NULL;
            size_t size = 0;
            QwirStatus status;
            txt_advance(parser);
            if (txt_expect(parser, TT_STRING, "quoted hex data after 'hex'", &token) != QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            status = txt_decode_hex_token(parser, token, &data, &size);
            if (status != QWIR_OK) {
                return status;
            }
            *out_value = qwir_value_bytes(data, size);
            return QWIR_OK;
        }
        return qwir__text_error_at(parser, first, QWIR_E_SYNTAX,
                            "unexpected identifier in value; expected a literal or reference");
    default:
        return qwir__text_error_at(parser, first, QWIR_E_SYNTAX, "expected a value");
    }
}

static void txt_parser_clear(TextParser *parser)
{
    QwirContext *context = parser->context;
    uint32_t index;
    uint32_t inner;

    for (index = 0; index < parser->module_count; index++) {
        TextModuleInfo *module = &parser->modules[index];
        qwir__free(context, module->name);
        for (inner = 0; inner < module->export_count; inner++) {
            qwir__free(context, module->exports[inner]);
        }
        qwir__free(context, module->exports);
        for (inner = 0; inner < module->import_count; inner++) {
            qwir__free(context, module->imports[inner].alias);
        }
        qwir__free(context, module->imports);
        for (inner = 0; inner < module->op_count; inner++) {
            qwir__free(context, module->ops[inner].name);
        }
        qwir__free(context, module->ops);
    }
    for (index = 0; index < parser->block_count; index++) {
        qwir__free(context, parser->blocks[index].name);
    }
    qwir__free(context, parser->blocks);
    qwir__free(context, parser->modules);
    qwir__free(context, parser->tokens);
    memset(parser, 0, sizeof(*parser));
}

static QwirStatus txt_parse_block_decl(TextParser *parser)
{
    const TextToken *keyword = txt_current(parser);
    const TextToken *name_token = NULL;
    const TextToken *data_token = NULL;
    const TextToken *type_token;
    char name[256];
    QwirTypeId type;
    QwirBlockId block_id = QWIR_BLOCK_ID_NONE;
    uint8_t *data = NULL;
    size_t data_size = 0;
    QwirStatus status;
    char *name_copy;
    size_t block_index;

    if (txt_expect_word(parser, "block", NULL) != QWIR_OK ||
        txt_expect(parser, TT_DOLLAR, "'$' after 'block'", NULL) != QWIR_OK ||
        txt_expect(parser, TT_IDENT, "block name", &name_token) != QWIR_OK ||
        txt_copy_token(parser, name_token, name, sizeof(name), NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    if (txt_find_block(parser, name, strlen(name)) != UINT32_MAX) {
        return qwir__text_error_at(parser, name_token, QWIR_E_DUPLICATE, "block $%s is declared twice",
                            name);
    }
    if (txt_expect(parser, TT_COLON, "':' after block name", NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    type_token = txt_current(parser);
    if (txt_parse_type(parser, &type) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    if (txt_expect(parser, TT_EQUAL, "'=' before block data", NULL) != QWIR_OK ||
        txt_expect_word(parser, "hex", NULL) != QWIR_OK ||
        txt_expect(parser, TT_STRING, "quoted hex data", &data_token) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    status = txt_decode_hex_token(parser, data_token, &data, &data_size);
    if (status != QWIR_OK) {
        return status;
    }
    if (txt_expect(parser, TT_SEMICOLON, "';' after block declaration", NULL) != QWIR_OK) {
        qwir__free(parser->context, data);
        return parser->context->diagnostic.code;
    }
    status = qwir_txn_block_create(parser->transaction, type, &block_id);
    if (status == QWIR_OK && data_size != 0) {
        status = qwir_txn_block_append(parser->transaction, block_id, data, data_size);
    }
    qwir__free(parser->context, data);
    if (status != QWIR_OK) {
        return txt_txn_error_at(parser, type_token, status);
    }
    status = qwir__reserve_array(parser->context, (void **)&parser->blocks,
                                 &parser->block_capacity, parser->block_count + 1,
                                 sizeof(TextBlockDecl));
    if (status != QWIR_OK) {
        return qwir__text_error_at(parser, keyword, status, "allocation failed while declaring block");
    }
    name_copy = qwir__strdup(parser->context, name, &status);
    if (name_copy == NULL) {
        return qwir__text_error_at(parser, keyword, status, "allocation failed while declaring block");
    }
    block_index = parser->block_count;
    parser->blocks[block_index].name = name_copy;
    parser->blocks[block_index].id = block_id;
    parser->blocks[block_index].type = type;
    parser->blocks[block_index].size = (uint64_t)data_size;
    parser->block_count++;
    return QWIR_OK;
}

static QwirStatus txt_parse_import(TextParser *parser)
{
    TextModuleInfo *module = &parser->modules[parser->current_module];
    const TextToken *keyword = txt_current(parser);
    const TextToken *alias_token = NULL;
    const TextToken *target_token = NULL;
    char alias[256];
    char *target_text = NULL;
    size_t target_size = 0;
    uint32_t target_index;
    char *alias_copy;
    QwirStatus status;
    size_t import_index;

    if (txt_expect_word(parser, "import", NULL) != QWIR_OK ||
        txt_expect(parser, TT_IDENT, "import alias", &alias_token) != QWIR_OK ||
        txt_copy_token(parser, alias_token, alias, sizeof(alias), NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    if (txt_find_import(module, alias, strlen(alias)) != UINT32_MAX) {
        return qwir__text_error_at(parser, alias_token, QWIR_E_DUPLICATE,
                            "import alias '%s' is declared twice in this module", alias);
    }
    if (txt_expect(parser, TT_EQUAL, "'=' after import alias", NULL) != QWIR_OK ||
        txt_expect(parser, TT_STRING, "quoted module name", &target_token) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    status = txt_decode_string_token(parser, target_token, &target_text, &target_size);
    if (status != QWIR_OK) {
        return status;
    }
    if (!qwir__ident_dots(target_text, target_size, 1, 0)) {
        qwir__free(parser->context, target_text);
        return qwir__text_error_at(parser, target_token, QWIR_E_SYNTAX,
                            "imported module name is not a dotted identifier");
    }
    target_index = txt_find_module(parser, target_text, target_size);
    if (target_index == UINT32_MAX || target_index >= parser->current_module) {
        qwir__free(parser->context, target_text);
        return qwir__text_error_at(parser, target_token, QWIR_E_NOT_FOUND,
                            "imported module must be declared earlier in this document");
    }
    qwir__free(parser->context, target_text);
    if (txt_expect(parser, TT_SEMICOLON, "';' after import", NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    status = qwir__reserve_array(parser->context, (void **)&module->imports,
                                 &module->import_capacity, module->import_count + 1,
                                 sizeof(TextImport));
    if (status != QWIR_OK) {
        return qwir__text_error_at(parser, keyword, status, "allocation failed while importing module");
    }
    alias_copy = qwir__strdup(parser->context, alias, &status);
    if (alias_copy == NULL) {
        return qwir__text_error_at(parser, keyword, status, "allocation failed while importing module");
    }
    import_index = module->import_count;
    module->imports[import_index].alias = alias_copy;
    module->imports[import_index].module_index = target_index;
    module->import_count++;
    return QWIR_OK;
}

static QwirStatus txt_parse_export(TextParser *parser)
{
    TextModuleInfo *module = &parser->modules[parser->current_module];
    const TextToken *keyword = txt_current(parser);
    const TextToken *name_token = NULL;
    char name[256];
    QwirStatus status;
    char *name_copy;
    size_t export_index;

    if (txt_expect_word(parser, "export", NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    for (;;) {
        if (txt_expect(parser, TT_AT, "'@' before exported name", NULL) != QWIR_OK ||
            txt_expect(parser, TT_IDENT, "exported object name", &name_token) != QWIR_OK ||
            txt_copy_token(parser, name_token, name, sizeof(name), NULL) != QWIR_OK) {
            return parser->context->diagnostic.code;
        }
        if (txt_module_exports(module, name, strlen(name))) {
            return qwir__text_error_at(parser, name_token, QWIR_E_DUPLICATE,
                                "symbol @%s is exported twice", name);
        }
        if (!txt_find_object(parser, module->name, name, strlen(name), NULL, NULL)) {
            return qwir__text_error_at(parser, name_token, QWIR_E_NOT_FOUND,
                                "cannot export undeclared symbol @%s", name);
        }
        status = qwir__reserve_array(parser->context, (void **)&module->exports,
                                     &module->export_capacity, module->export_count + 1,
                                     sizeof(char *));
        if (status != QWIR_OK) {
            return qwir__text_error_at(parser, keyword, status, "allocation failed while exporting");
        }
        name_copy = qwir__strdup(parser->context, name, &status);
        if (name_copy == NULL) {
            return qwir__text_error_at(parser, keyword, status, "allocation failed while exporting");
        }
        export_index = module->export_count;
        module->exports[export_index] = name_copy;
        module->export_count++;
        if (txt_current(parser)->kind == TT_COMMA) {
            txt_advance(parser);
            continue;
        }
        return txt_expect(parser, TT_SEMICOLON, "';' after export list", NULL);
    }
}

static QwirStatus txt_prescan_objects(TextParser *parser, const TextModuleInfo *module)
{
    uint32_t scan = parser->cursor;
    uint32_t depth = 0;
    char name[256];

    while (scan < parser->token_count) {
        const TextToken *token = &parser->tokens[scan];
        if (token->kind == TT_LBRACE) {
            depth++;
            scan++;
            continue;
        }
        if (token->kind == TT_RBRACE) {
            if (depth == 0) {
                break;
            }
            depth--;
            scan++;
            continue;
        }
        if (depth == 0 && token->kind == TT_AT && scan + 2 < parser->token_count &&
            parser->tokens[scan + 1].kind == TT_IDENT &&
            parser->tokens[scan + 2].kind == TT_COLON) {
            uint32_t after_type = scan + 3;
            QwirTypeId type;
            QwirObjectId id;
            QwirStatus status;
            if (txt_copy_token(parser, &parser->tokens[scan + 1], name, sizeof(name), NULL) !=
                QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            if (txt_parse_type_at(parser, &after_type, &type) != QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            if (after_type < parser->token_count &&
                parser->tokens[after_type].kind == TT_LBRACE) {
                status = qwir_txn_add_object(parser->transaction, type, module->name, name, &id);
                if (status != QWIR_OK) {
                    return txt_txn_error_at(parser, token, status);
                }
                scan = after_type;
                continue;
            }
        }
        scan++;
    }
    return QWIR_OK;
}

static QwirStatus txt_parse_object(TextParser *parser)
{
    const TextToken *start = txt_current(parser);
    const TextToken *name_token = NULL;
    char name[256];
    QwirTypeId type;
    QwirObjectId object = QWIR_OBJECT_ID_NONE;
    QwirTypeId existing_type;
    QwirStatus status;

    if (txt_expect(parser, TT_AT, "'@' to declare an object", NULL) != QWIR_OK ||
        txt_expect(parser, TT_IDENT, "object symbol", &name_token) != QWIR_OK ||
        txt_copy_token(parser, name_token, name, sizeof(name), NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    if (!txt_find_object(parser, parser->modules[parser->current_module].name, name, strlen(name),
                         &object, &existing_type)) {
        return qwir__text_error_at(parser, start, QWIR_E_NOT_FOUND,
                            "object @%s was not declared in the module prescan", name);
    }
    if (txt_expect(parser, TT_COLON, "':' after object symbol", NULL) != QWIR_OK ||
        txt_parse_type(parser, &type) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    if (type != existing_type) {
        return qwir__text_error_at(parser, name_token, QWIR_E_TYPE_MISMATCH,
                            "object @%s changed type between declaration and body", name);
    }
    if (txt_expect(parser, TT_LBRACE, "'{' before object body", NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    for (;;) {
        const TextToken *item = txt_current(parser);
        if (item->kind == TT_RBRACE) {
            txt_advance(parser);
            break;
        }
        if (item->kind == TT_EOF) {
            return qwir__text_error_at(parser, item, QWIR_E_SYNTAX,
                                "unexpected end of input inside object body");
        }
        if (txt_token_is(parser, item, "link") && txt_peek(parser, 1)->kind != TT_EQUAL) {
            char relation_name[256];
            const QwirRelationRecord *relation = NULL;
            QwirObjectId target;
            QwirTypeId target_type;
            uint32_t index;
            if (txt_advance(parser), txt_parse_dotted(parser, 1, relation_name,
                                                      sizeof(relation_name), NULL) != QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            for (index = 0; index < parser->context->relation_count; index++) {
                if (strcmp(parser->context->relations[index].name, relation_name) == 0) {
                    relation = &parser->context->relations[index];
                    break;
                }
            }
            if (relation == NULL) {
                return qwir__text_error_at(parser, item, QWIR_E_NOT_FOUND,
                                    "relation '%s' is not registered on this context",
                                    relation_name);
            }
            if (txt_expect(parser, TT_ARROW, "'->' after relation name", NULL) != QWIR_OK ||
                txt_parse_object_ref(parser, &target, &target_type) != QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            status = qwir_txn_link(parser->transaction, relation->id, object, target);
            if (status != QWIR_OK) {
                return txt_txn_error_at(parser, item, status);
            }
            if (txt_expect(parser, TT_SEMICOLON, "';' after link", NULL) != QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            continue;
        }
        {
            const TextToken *key_token = NULL;
            char key[256];
            QwirValue value;
            if (txt_expect(parser, TT_IDENT, "property name or 'link'", &key_token) != QWIR_OK ||
                txt_copy_token(parser, key_token, key, sizeof(key), NULL) != QWIR_OK ||
                txt_expect(parser, TT_EQUAL, "'=' after property name", NULL) != QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            status = txt_parse_value(parser, &value);
            if (status != QWIR_OK) {
                return status;
            }
            if (txt_expect(parser, TT_SEMICOLON, "';' after property value", NULL) != QWIR_OK) {
                qwir__value_clear(parser->context, &value);
                return parser->context->diagnostic.code;
            }
            status = qwir_txn_set_property(parser->transaction, object, key, &value);
            qwir__value_clear(parser->context, &value);
            if (status != QWIR_OK) {
                return txt_txn_error_at(parser, key_token, status);
            }
        }
    }
    if (txt_current(parser)->kind == TT_SEMICOLON) {
        txt_advance(parser);
    }
    return QWIR_OK;
}

static QwirStatus txt_parse_operation(TextParser *parser)
{
    TextModuleInfo *module = &parser->modules[parser->current_module];
    const TextToken *start = txt_current(parser);
    const TextToken *name_token = NULL;
    const TextToken *argument_token;
    char name[256];
    char qualified_name[256];
    size_t qualified_length;
    QwirTypeId result_type;
    QwirValueId value_id = QWIR_VALUE_ID_NONE;
    QwirOperationRecord *operation;
    QwirStatus status;
    char *name_copy;
    size_t op_index;

    if (txt_expect(parser, TT_PERCENT, "'%' to declare an operation value", NULL) != QWIR_OK ||
        txt_expect(parser, TT_IDENT, "operation value name", &name_token) != QWIR_OK ||
        txt_copy_token(parser, name_token, name, sizeof(name), NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    if (txt_module_has_op(module, name, strlen(name))) {
        return qwir__text_error_at(parser, name_token, QWIR_E_DUPLICATE,
                            "value %%%s is already defined in this module", name);
    }
    parser->pending_operation = 1;
    parser->pending_name_index = (uint32_t)(name_token - parser->tokens);
    if (txt_expect(parser, TT_COLON, "':' after value name", NULL) != QWIR_OK ||
        txt_parse_type(parser, &result_type) != QWIR_OK ||
        txt_expect(parser, TT_EQUAL, "'=' before operation name", NULL) != QWIR_OK ||
        txt_parse_dotted(parser, 2, qualified_name, sizeof(qualified_name),
                         &qualified_length) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    if (txt_expect(parser, TT_LPAREN, "'(' after operation name", NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    status = qwir_txn_add_operation(parser->transaction, module->name, qualified_name,
                                    result_type, &value_id);
    if (status != QWIR_OK) {
        return txt_txn_error_at(parser, start, status);
    }
    operation = qwir__operation_find_mut(&parser->transaction->state, value_id, NULL);
    if (operation == NULL) {
        return qwir__text_error_at(parser, start, QWIR_E_NOT_FOUND, "new operation value is missing");
    }
    if (txt_current(parser)->kind != TT_RPAREN) {
        for (;;) {
            const TextToken *argument_start = txt_current(parser);
            bool named = argument_start->kind == TT_IDENT &&
                         txt_peek(parser, 1)->kind == TT_EQUAL;
            char key[256];
            const TextToken *key_token = argument_start;
            QwirValue argument;
            uint32_t parameter_index;

            if (named) {
                if (txt_copy_token(parser, argument_start, key, sizeof(key), NULL) != QWIR_OK) {
                    return parser->context->diagnostic.code;
                }
                txt_advance(parser);
                if (txt_expect(parser, TT_EQUAL, "'=' after parameter name", NULL) != QWIR_OK) {
                    return parser->context->diagnostic.code;
                }
                for (parameter_index = 0; parameter_index < operation->parameter_count;
                     parameter_index++) {
                    if (strcmp(operation->parameters[parameter_index].key, key) == 0) {
                        return qwir__text_error_at(parser, key_token, QWIR_E_DUPLICATE,
                                            "operation parameter '%s' is repeated", key);
                    }
                }
            }
            argument_token = txt_current(parser);
            status = txt_parse_value(parser, &argument);
            if (status != QWIR_OK) {
                return status;
            }
            if (named) {
                status = qwir_txn_operation_set_parameter(parser->transaction, value_id, key,
                                                          &argument);
            } else {
                status = qwir_txn_operation_add_input(parser->transaction, value_id, &argument);
            }
            qwir__value_clear(parser->context, &argument);
            if (status != QWIR_OK) {
                return txt_txn_error_at(parser, argument_token, status);
            }
            if (txt_current(parser)->kind == TT_COMMA) {
                txt_advance(parser);
                if (txt_current(parser)->kind == TT_RPAREN) {
                    txt_advance(parser);
                    break;
                }
                continue;
            }
            if (txt_expect(parser, TT_RPAREN, "')' after operation arguments", NULL) != QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            break;
        }
    } else {
        txt_advance(parser);
    }
    if (txt_expect(parser, TT_SEMICOLON, "';' after operation", NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    status = qwir__reserve_array(parser->context, (void **)&module->ops, &module->op_capacity,
                                 module->op_count + 1, sizeof(TextOpName));
    if (status != QWIR_OK) {
        return qwir__text_error_at(parser, start, status, "allocation failed while recording operation");
    }
    name_copy = qwir__strdup(parser->context, name, &status);
    if (name_copy == NULL) {
        return qwir__text_error_at(parser, start, status, "allocation failed while recording operation");
    }
    op_index = module->op_count;
    module->ops[op_index].name = name_copy;
    module->ops[op_index].value = value_id;
    module->ops[op_index].result_type = result_type;
    module->op_count++;
    parser->pending_operation = 0;
    (void)qualified_length;
    return QWIR_OK;
}

static QwirStatus txt_parse_module(TextParser *parser)
{
    const TextToken *keyword = txt_current(parser);
    const TextToken *name_token = NULL;
    char name[256];
    size_t name_length = 0;
    TextModuleInfo *module;
    QwirStatus status;
    char *name_copy;
    uint32_t module_index;
    const TextToken *body_start;

    if (txt_expect_word(parser, "module", NULL) != QWIR_OK ||
        txt_parse_dotted(parser, 1, name, sizeof(name), &name_length) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    if (txt_find_module(parser, name, name_length) != UINT32_MAX) {
        return qwir__text_error_at(parser, keyword, QWIR_E_DUPLICATE, "module %s is declared twice",
                            name);
    }
    if (txt_expect(parser, TT_LBRACE, "'{' after module name", NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    status = qwir__reserve_array(parser->context, (void **)&parser->modules,
                                 &parser->module_capacity, parser->module_count + 1,
                                 sizeof(TextModuleInfo));
    if (status != QWIR_OK) {
        return qwir__text_error_at(parser, keyword, status, "allocation failed while declaring module");
    }
    name_copy = qwir__strndup(parser->context, name, name_length, &status);
    if (name_copy == NULL) {
        return qwir__text_error_at(parser, keyword, status, "allocation failed while declaring module");
    }
    module_index = parser->module_count;
    module = &parser->modules[module_index];
    memset(module, 0, sizeof(*module));
    module->name = name_copy;
    parser->module_count++;
    parser->current_module = module_index;
    body_start = txt_current(parser);

    status = txt_prescan_objects(parser, module);
    if (status != QWIR_OK) {
        return status;
    }
    for (;;) {
        const TextToken *token = txt_current(parser);
        if (token->kind == TT_RBRACE) {
            txt_advance(parser);
            break;
        }
        if (token->kind == TT_EOF) {
            return qwir__text_error_at(parser, token, QWIR_E_SYNTAX,
                                "unexpected end of input inside module %s", module->name);
        }
        if (token->kind == TT_AT) {
            status = txt_parse_object(parser);
        } else if (token->kind == TT_PERCENT) {
            status = txt_parse_operation(parser);
        } else if (txt_token_is(parser, token, "import")) {
            status = txt_parse_import(parser);
        } else if (txt_token_is(parser, token, "export")) {
            status = txt_parse_export(parser);
        } else {
            return qwir__text_error_at(parser, token, QWIR_E_SYNTAX,
                                "expected import, export, @object or %%operation in module");
        }
        if (status != QWIR_OK) {
            return status;
        }
    }
    if (txt_current(parser)->kind == TT_SEMICOLON) {
        txt_advance(parser);
    }
    (void)name_token;
    (void)body_start;
    return QWIR_OK;
}

static QwirStatus txt_parse_document(TextParser *parser)
{
    const TextToken *token;
    QwirStatus status;

    if (txt_expect_word(parser, "qwir", NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    token = txt_current(parser);
    if (token->kind != TT_NUMBER || token->length != 3 ||
        memcmp(parser->input + token->start, "0.1", 3) != 0) {
        return qwir__text_error_at(parser, token, QWIR_E_VERSION,
                            "unsupported QWIR text version; this prototype reads 0.1");
    }
    txt_advance(parser);
    if (txt_expect(parser, TT_SEMICOLON, "';' after qwir version", NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    while (txt_token_is(parser, txt_current(parser), "block")) {
        status = txt_parse_block_decl(parser);
        if (status != QWIR_OK) {
            return status;
        }
    }
    while (txt_token_is(parser, txt_current(parser), "module")) {
        status = txt_parse_module(parser);
        if (status != QWIR_OK) {
            return status;
        }
    }
    if (txt_current(parser)->kind != TT_EOF) {
        return qwir__text_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                            "unexpected token after document (blocks must precede modules)");
    }
    return QWIR_OK;
}

QwirStatus qwir_text_decode(QwirContext *context, const char *text, size_t size,
                            QwirSnapshot **out_snapshot)
{
    TextParser parser;
    QwirSnapshot *root = NULL;
    QwirSnapshot *result = NULL;
    QwirTransaction *transaction = NULL;
    QwirStatus status;

    if (out_snapshot != NULL) {
        *out_snapshot = NULL;
    }
    if (context == NULL || text == NULL || out_snapshot == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "null argument to text_decode");
    }
    memset(&parser, 0, sizeof(parser));
    parser.context = context;
    parser.input = text;
    parser.input_size = size;
    status = qwir__text_tokenize(&parser);
    if (status != QWIR_OK) {
        txt_parser_clear(&parser);
        return status;
    }
    status = qwir_snapshot_create(context, &root);
    if (status != QWIR_OK) {
        txt_parser_clear(&parser);
        return status;
    }
    status = qwir_txn_begin(context, root, &transaction);
    if (status != QWIR_OK) {
        qwir_snapshot_release(root);
        txt_parser_clear(&parser);
        return status;
    }
    status = qwir__txn_prepare_import(transaction, 1, 1, 1, 1);
    if (status != QWIR_OK) {
        qwir_txn_release(transaction);
        qwir_snapshot_release(root);
        txt_parser_clear(&parser);
        return status;
    }
    parser.transaction = transaction;
    status = txt_parse_document(&parser);
    if (status == QWIR_OK) {
        QwirTransaction *committing = transaction;
        transaction = NULL;
        status = qwir_txn_commit(committing, &result);
    } else {
        qwir_txn_release(transaction);
        transaction = NULL;
    }
    qwir_snapshot_release(root);
    txt_parser_clear(&parser);
    if (status != QWIR_OK) {
        qwir_snapshot_release(result);
        return status;
    }
    *out_snapshot = result;
    return QWIR_OK;
}

void qwir_text_free(QwirContext *context, char *text)
{
    if (context != NULL) {
        qwir__free(context, text);
    }
}
