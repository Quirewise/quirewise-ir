#include "ir_internal.h"

#include "quirewise/ir/text.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ========================================================================== */
/* QWIR 0.1 text codec: hand-written lexer, parser and canonical writer.       */
/* ========================================================================== */

typedef enum TextTokenKind {
    TT_EOF = 0,
    TT_IDENT,
    TT_NUMBER,
    TT_STRING,
    TT_LBRACE,
    TT_RBRACE,
    TT_LPAREN,
    TT_RPAREN,
    TT_LBRACKET,
    TT_RBRACKET,
    TT_SEMICOLON,
    TT_COMMA,
    TT_COLON,
    TT_EQUAL,
    TT_AT,
    TT_PERCENT,
    TT_DOLLAR,
    TT_DOT,
    TT_ARROW
} TextTokenKind;

typedef struct TextToken {
    TextTokenKind kind;
    uint32_t line;
    uint32_t column;
    size_t start;
    size_t length;
} TextToken;

typedef struct TextBlockDecl {
    char *name;
    QwirBlockId id;
    QwirTypeId type;
    uint64_t size;
} TextBlockDecl;

typedef struct TextImport {
    char *alias;
    uint32_t module_index;
} TextImport;

typedef struct TextOpName {
    char *name;
    QwirValueId value;
    QwirTypeId result_type;
} TextOpName;

typedef struct TextModuleInfo {
    char *name;
    char **exports;
    uint32_t export_count;
    uint32_t export_capacity;
    TextImport *imports;
    uint32_t import_count;
    uint32_t import_capacity;
    TextOpName *ops;
    uint32_t op_count;
    uint32_t op_capacity;
} TextModuleInfo;

typedef struct TextParser {
    QwirContext *context;
    QwirTransaction *transaction;
    const char *input;
    size_t input_size;
    TextToken *tokens;
    uint32_t token_count;
    uint32_t token_capacity;
    uint32_t cursor;
    TextBlockDecl *blocks;
    uint32_t block_count;
    uint32_t block_capacity;
    TextModuleInfo *modules;
    uint32_t module_count;
    uint32_t module_capacity;
    uint32_t current_module;
    int pending_operation;
    uint32_t pending_name_index;
    QwirValueId pending_value;
    char diagnostic_copy[QWIR_DIAG_CAPACITY];
} TextParser;

static const TextToken *txt_peek(const TextParser *parser, uint32_t offset)
{
    uint32_t index = parser->cursor + offset;
    static const TextToken eof = { TT_EOF, 0, 0, 0, 0 };
    if (index >= parser->token_count) {
        return &eof;
    }
    return &parser->tokens[index];
}

static const TextToken *txt_current(const TextParser *parser)
{
    return txt_peek(parser, 0);
}

static const TextToken *txt_advance(TextParser *parser)
{
    const TextToken *token = txt_current(parser);
    if (parser->cursor + 1 < parser->token_count) {
        parser->cursor++;
    }
    return token;
}

static bool txt_token_is(const TextParser *parser, const TextToken *token, const char *word)
{
    size_t size = strlen(word);
    return token->kind == TT_IDENT && token->length == size &&
           memcmp(parser->input + token->start, word, size) == 0;
}

static QwirStatus txt_error_at(TextParser *parser, const TextToken *token, QwirStatus status,
                               const char *format, ...)
{
    char message[QWIR_DIAG_CAPACITY];
    va_list arguments;
    message[0] = '\0';
    if (format != NULL) {
        va_start(arguments, format);
        (void)vsnprintf(message, sizeof(message), format, arguments);
        va_end(arguments);
        message[sizeof(message) - 1] = '\0';
    }
    return qwir__diag_ex(parser->context, status, token->start, token->line, token->column,
                         QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE, "%s", message);
}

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

static QwirStatus txt_push_token(TextParser *parser, TextTokenKind kind, size_t start,
                                 size_t length, uint32_t line, uint32_t column)
{
    TextToken *token;
    QwirStatus status;

    status = qwir__reserve_array(parser->context, (void **)&parser->tokens,
                                 &parser->token_capacity, parser->token_count + 1,
                                 sizeof(TextToken));
    if (status != QWIR_OK) {
        return txt_error_at(parser, txt_current(parser), status,
                            "allocation failed while tokenizing text");
    }
    token = &parser->tokens[parser->token_count++];
    token->kind = kind;
    token->line = line;
    token->column = column;
    token->start = start;
    token->length = length;
    return QWIR_OK;
}

static void txt_lex_advance(const char *input, size_t size, size_t *position, uint32_t *line,
                            uint32_t *column)
{
    if (*position >= size) {
        return;
    }
    if (input[*position] == '\n') {
        (*line)++;
        *column = 1;
    } else {
        (*column)++;
    }
    (*position)++;
}

static bool txt_hex_digit(char character)
{
    return (character >= '0' && character <= '9') ||
           (character >= 'a' && character <= 'f') ||
           (character >= 'A' && character <= 'F');
}

static QwirStatus txt_tokenize(TextParser *parser)
{
    const char *input = parser->input;
    size_t size = parser->input_size;
    size_t position = 0;
    uint32_t line = 1;
    uint32_t column = 1;

    while (position < size) {
        unsigned char character = (unsigned char)input[position];
        uint32_t token_line = line;
        uint32_t token_column = column;
        size_t start;
        TextTokenKind kind;

        if (character == ' ' || character == '\t' || character == '\r' ||
            character == '\n') {
            txt_lex_advance(input, size, &position, &line, &column);
            continue;
        }
        if (character == '/') {
            if (position + 1 < size && input[position + 1] == '/') {
                txt_lex_advance(input, size, &position, &line, &column);
                txt_lex_advance(input, size, &position, &line, &column);
                while (position < size && input[position] != '\n') {
                    txt_lex_advance(input, size, &position, &line, &column);
                }
                continue;
            }
            if (position + 1 < size && input[position + 1] == '*') {
                size_t comment_start = position;
                uint32_t comment_line = line;
                uint32_t comment_column = column;
                txt_lex_advance(input, size, &position, &line, &column);
                txt_lex_advance(input, size, &position, &line, &column);
                while (position + 1 < size &&
                       !(input[position] == '*' && input[position + 1] == '/')) {
                    txt_lex_advance(input, size, &position, &line, &column);
                }
                if (position + 1 >= size) {
                    return qwir__diag_ex(parser->context, QWIR_E_SYNTAX, comment_start,
                                         comment_line, comment_column,
                                         QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                                         "unterminated block comment");
                }
                txt_lex_advance(input, size, &position, &line, &column);
                txt_lex_advance(input, size, &position, &line, &column);
                continue;
            }
            return qwir__diag_ex(parser->context, QWIR_E_SYNTAX, position, line, column,
                                 QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                                 "unexpected '/' outside a comment");
        }
        start = position;
        if (character == '"') {
            size_t content_start;
            txt_lex_advance(input, size, &position, &line, &column);
            content_start = position;
            for (;;) {
                if (position >= size) {
                    return qwir__diag_ex(parser->context, QWIR_E_SYNTAX, start, token_line,
                                         token_column, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                                         "unterminated string literal");
                }
                character = (unsigned char)input[position];
                if (character == '"') {
                    size_t content_length = position - content_start;
                    txt_lex_advance(input, size, &position, &line, &column);
                    if (txt_push_token(parser, TT_STRING, content_start, content_length,
                                       token_line, token_column) != QWIR_OK) {
                        return parser->context->diagnostic.code;
                    }
                    break;
                }
                if (character == '\\') {
                    txt_lex_advance(input, size, &position, &line, &column);
                    if (position >= size) {
                        return qwir__diag_ex(parser->context, QWIR_E_SYNTAX, start, token_line,
                                             token_column, QWIR_OBJECT_ID_NONE,
                                             QWIR_VALUE_ID_NONE, "unterminated string escape");
                    }
                    character = (unsigned char)input[position];
                    if (character == 'x') {
                        txt_lex_advance(input, size, &position, &line, &column);
                        if (position + 1 >= size || !txt_hex_digit(input[position]) ||
                            !txt_hex_digit(input[position + 1])) {
                            return qwir__diag_ex(parser->context, QWIR_E_SYNTAX, position, line,
                                                 column, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                                                 "\\x escape requires exactly two hex digits");
                        }
                        txt_lex_advance(input, size, &position, &line, &column);
                        txt_lex_advance(input, size, &position, &line, &column);
                    } else if (character == '"' || character == '\\' || character == 'n' ||
                               character == 'r' || character == 't' || character == '0') {
                        txt_lex_advance(input, size, &position, &line, &column);
                    } else {
                        return qwir__diag_ex(parser->context, QWIR_E_SYNTAX, position, line, column,
                                             QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                                             "unsupported string escape");
                    }
                    continue;
                }
                if (character < 0x20u) {
                    return qwir__diag_ex(parser->context, QWIR_E_SYNTAX, position, line, column,
                                         QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                                         "raw control character in string literal");
                }
                txt_lex_advance(input, size, &position, &line, &column);
            }
            continue;
        }
        if ((character >= 'A' && character <= 'Z') ||
            (character >= 'a' && character <= 'z') || character == '_') {
            txt_lex_advance(input, size, &position, &line, &column);
            while (position < size) {
                character = (unsigned char)input[position];
                if (!((character >= 'A' && character <= 'Z') ||
                      (character >= 'a' && character <= 'z') ||
                      (character >= '0' && character <= '9') ||
                      character == '_' || character == '-')) {
                    break;
                }
                txt_lex_advance(input, size, &position, &line, &column);
            }
            if (txt_push_token(parser, TT_IDENT, start, position - start, token_line,
                               token_column) != QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            continue;
        }
        if ((character >= '0' && character <= '9') ||
            (character == '-' && position + 1 < size &&
             input[position + 1] >= '0' && input[position + 1] <= '9')) {
            if (character == '-') {
                txt_lex_advance(input, size, &position, &line, &column);
            }
            while (position < size && input[position] >= '0' && input[position] <= '9') {
                txt_lex_advance(input, size, &position, &line, &column);
            }
            if (position + 1 < size && input[position] == '.' &&
                input[position + 1] >= '0' && input[position + 1] <= '9') {
                txt_lex_advance(input, size, &position, &line, &column);
                while (position < size && input[position] >= '0' && input[position] <= '9') {
                    txt_lex_advance(input, size, &position, &line, &column);
                }
            }
            if (position < size && (input[position] == 'e' || input[position] == 'E')) {
                size_t probe = position + 1;
                if (probe < size && (input[probe] == '+' || input[probe] == '-')) {
                    probe++;
                }
                if (probe < size && input[probe] >= '0' && input[probe] <= '9') {
                    while (position < probe) {
                        txt_lex_advance(input, size, &position, &line, &column);
                    }
                    while (position < size && input[position] >= '0' && input[position] <= '9') {
                        txt_lex_advance(input, size, &position, &line, &column);
                    }
                }
            }
            while (position < size &&
                   ((input[position] >= 'a' && input[position] <= 'z') ||
                    (input[position] >= 'A' && input[position] <= 'Z'))) {
                txt_lex_advance(input, size, &position, &line, &column);
            }
            if (txt_push_token(parser, TT_NUMBER, start, position - start, token_line,
                               token_column) != QWIR_OK) {
                return parser->context->diagnostic.code;
            }
            continue;
        }
        if (character == '-' && position + 1 < size && input[position + 1] == '>') {
            txt_lex_advance(input, size, &position, &line, &column);
            txt_lex_advance(input, size, &position, &line, &column);
            kind = TT_ARROW;
        } else {
            switch (character) {
            case '{': kind = TT_LBRACE; break;
            case '}': kind = TT_RBRACE; break;
            case '(': kind = TT_LPAREN; break;
            case ')': kind = TT_RPAREN; break;
            case '[': kind = TT_LBRACKET; break;
            case ']': kind = TT_RBRACKET; break;
            case ';': kind = TT_SEMICOLON; break;
            case ',': kind = TT_COMMA; break;
            case ':': kind = TT_COLON; break;
            case '=': kind = TT_EQUAL; break;
            case '@': kind = TT_AT; break;
            case '%': kind = TT_PERCENT; break;
            case '$': kind = TT_DOLLAR; break;
            case '.': kind = TT_DOT; break;
            default:
                return qwir__diag_ex(parser->context, QWIR_E_SYNTAX, position, line, column,
                                     QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                                     "unexpected character 0x%02x", character);
            }
            txt_lex_advance(input, size, &position, &line, &column);
        }
        if (txt_push_token(parser, kind, start, position - start, token_line, token_column) !=
            QWIR_OK) {
            return parser->context->diagnostic.code;
        }
    }
    return txt_push_token(parser, TT_EOF, size, 0, line, column);
}

static QwirStatus txt_expect(TextParser *parser, TextTokenKind kind, const char *description,
                             const TextToken **out_token)
{
    const TextToken *token = txt_current(parser);
    if (token->kind != kind) {
        return txt_error_at(parser, token, QWIR_E_SYNTAX, "expected %s", description);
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
        return txt_error_at(parser, token, QWIR_E_SYNTAX, "expected '%s'", word);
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
        return txt_error_at(parser, token, QWIR_E_LIMIT,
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
            return txt_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                                "unexpected end of input in dotted identifier");
        }
        token = &parser->tokens[*position];
        if (token->kind != TT_IDENT) {
            return txt_error_at(parser, token, QWIR_E_SYNTAX,
                                "expected identifier in dotted name");
        }
        if (token->length >= capacity - length) {
            return txt_error_at(parser, token, QWIR_E_LIMIT,
                                "dotted identifier exceeds %zu bytes", capacity - 1);
        }
        memcpy(buffer + length, parser->input + token->start, token->length);
        length += token->length;
        parts++;
        (*position)++;
        if (*position < parser->token_count &&
            parser->tokens[*position].kind == TT_DOT) {
            if (length + 1 >= capacity) {
                return txt_error_at(parser, token, QWIR_E_LIMIT,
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
        return txt_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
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
        return txt_error_at(parser, token, QWIR_E_SYNTAX, "expected an unsigned integer");
    }
    for (index = 0; index < token->length; index++) {
        unsigned char character = (unsigned char)parser->input[token->start + index];
        uint64_t digit;
        if (character < '0' || character > '9') {
            return txt_error_at(parser, token, QWIR_E_SYNTAX, "expected an unsigned integer");
        }
        digit = (uint64_t)(character - '0');
        if (value > (UINT64_MAX - digit) / UINT64_C(10)) {
            return txt_error_at(parser, token, QWIR_E_OVERFLOW,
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
        return txt_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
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
            return txt_error_at(parser, first, QWIR_E_TYPE_MISMATCH,
                                "unknown builtin type '%s'", name_buffer);
        }
        (*position)++;
        *out_type = (QwirTypeId)builtin;
        return QWIR_OK;
    }
    if (first->kind != TT_IDENT) {
        return txt_error_at(parser, first, QWIR_E_SYNTAX, "expected a type reference");
    }
    if (txt_parse_dotted_at(parser, position, 1, namespace_buffer, sizeof(namespace_buffer),
                            &namespace_length) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    if (*position >= parser->token_count ||
        parser->tokens[*position].kind != TT_COLON) {
        return txt_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                            "expected ':' in custom type reference");
    }
    (*position)++;
    if (*position >= parser->token_count ||
        parser->tokens[*position].kind != TT_IDENT) {
        return txt_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                            "expected type name after ':'");
    }
    if (txt_copy_token(parser, &parser->tokens[*position], name_buffer, sizeof(name_buffer),
                       &name_length) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    (*position)++;
    if (*position >= parser->token_count ||
        parser->tokens[*position].kind != TT_AT) {
        return txt_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                            "expected '@version' after type name");
    }
    (*position)++;
    if (*position >= parser->token_count ||
        parser->tokens[*position].kind != TT_NUMBER) {
        return txt_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
                            "expected numeric type version");
    }
    if (txt_parse_unsigned(parser, &parser->tokens[*position], &version) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    (*position)++;
    if (version == 0 || version > UINT32_MAX) {
        return txt_error_at(parser, first, QWIR_E_INVALID_ARGUMENT,
                            "type version must be between 1 and 4294967295");
    }
    record = qwir__type_by_key(parser->context, namespace_buffer, namespace_length, name_buffer,
                               name_length, (uint32_t)version);
    if (record == NULL) {
        return txt_error_at(parser, first, QWIR_E_TYPE_MISMATCH,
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
        return txt_error_at(parser, token, QWIR_E_SYNTAX, "expected string literal");
    }
    raw = parser->input + token->start;
    data = (char *)qwir__alloc(parser->context, token->length + 1, &status);
    if (data == NULL) {
        return txt_error_at(parser, token, status, "allocation failed while decoding string");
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
            return txt_error_at(parser, token, QWIR_E_SYNTAX, "unsupported string escape");
        }
    }
    data[written] = '\0';
    if (!qwir__utf8_valid((const uint8_t *)data, written)) {
        qwir__free(parser->context, data);
        return txt_error_at(parser, token, QWIR_E_INVALID_UTF8,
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
        return txt_error_at(parser, token, QWIR_E_SYNTAX, "expected quoted hex data");
    }
    raw = parser->input + token->start;
    if (token->length / 2 + 1 > 0) {
        data = (uint8_t *)qwir__alloc(parser->context, token->length / 2 + 1, &status);
        if (data == NULL) {
            return txt_error_at(parser, token, status, "allocation failed while decoding hex");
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
            return txt_error_at(parser, token, QWIR_E_SYNTAX,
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
        return txt_error_at(parser, token, QWIR_E_SYNTAX, "hex data has an odd number of digits");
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
        return txt_error_at(parser, token, QWIR_E_LIMIT,
                            "numeric literal is empty or too long");
    }
    memcpy(buffer, parser->input + token->start, token->length);
    buffer[token->length] = '\0';
    errno = 0;
    number = strtod(buffer, &end);
    if (end == buffer) {
        return txt_error_at(parser, token, QWIR_E_SYNTAX, "invalid numeric literal");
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
                return txt_error_at(parser, token, QWIR_E_OVERFLOW,
                                    "integer literal does not fit in 64 bits");
            }
            *out_value = qwir_value_int((int64_t)integer);
            return QWIR_OK;
        }
        if (!qwir__finite(number)) {
            return txt_error_at(parser, token, QWIR_E_OVERFLOW,
                                "floating point literal is not finite");
        }
        *out_value = qwir_value_float(number);
        return QWIR_OK;
    }
    if (strcmp(suffix, "pt") == 0) {
        if (!qwir__finite(number)) {
            return txt_error_at(parser, token, QWIR_E_OVERFLOW, "length literal is not finite");
        }
        *out_value = qwir_value_length(number);
    } else if (strcmp(suffix, "mm") == 0) {
        double points = number * 72.0 / 25.4;
        if (!qwir__finite(number) || !qwir__finite(points)) {
            return txt_error_at(parser, token, QWIR_E_OVERFLOW, "length literal is not finite");
        }
        *out_value = qwir_value_length(points);
    } else if (strcmp(suffix, "px") == 0) {
        if (!qwir__finite(number)) {
            return txt_error_at(parser, token, QWIR_E_OVERFLOW, "pixel literal is not finite");
        }
        *out_value = qwir_value_pixels(number);
    } else if (strcmp(suffix, "deg") == 0) {
        if (!qwir__finite(number)) {
            return txt_error_at(parser, token, QWIR_E_OVERFLOW, "angle literal is not finite");
        }
        *out_value = qwir_value_angle(number);
    } else if (strcmp(suffix, "ms") == 0) {
        if (!qwir__finite(number)) {
            return txt_error_at(parser, token, QWIR_E_OVERFLOW, "duration literal is not finite");
        }
        *out_value = qwir_value_duration(number);
    } else {
        return txt_error_at(parser, token, QWIR_E_SYNTAX, "unknown numeric unit '%s'", suffix);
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
                return txt_error_at(parser, symbol_token, QWIR_E_NOT_FOUND,
                                    "local object @%s is not declared in module %s", text,
                                    module->name);
            }
            return txt_error_at(parser, symbol_token, QWIR_E_NOT_FOUND,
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
            return txt_error_at(parser, first, QWIR_E_NOT_FOUND,
                                "import alias '%s' is not declared before use", alias);
        }
        target_index = module->imports[import_index].module_index;
        target_module = &parser->modules[target_index];
        symbol = parser->input + symbol_token->start;
        symbol_length = symbol_token->length;
        if (!txt_module_exports(target_module, symbol, symbol_length)) {
            return txt_error_at(parser, symbol_token, QWIR_E_NOT_FOUND,
                                "module %s does not export this symbol through alias '%s'",
                                target_module->name, alias);
        }
        if (!txt_find_object(parser, target_module->name, symbol, symbol_length, out_object,
                             out_type)) {
            return txt_error_at(parser, symbol_token, QWIR_E_NOT_FOUND,
                                "imported symbol is not declared in module %s",
                                target_module->name);
        }
        return QWIR_OK;
    }
    return txt_error_at(parser, first, QWIR_E_SYNTAX, "expected an object reference");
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
                return txt_error_at(parser, token, QWIR_E_CYCLE,
                                    "operation %%%s depends on itself", name);
            }
        }
        op_name = txt_find_op(module, name, name_length);
        if (op_name == NULL) {
            return txt_error_at(parser, token, QWIR_E_NOT_FOUND,
                                "operation value %%%s is used before its definition", name);
        }
        operation = qwir__operation_find(&parser->transaction->state, op_name->value, NULL);
        if (operation == NULL) {
            return txt_error_at(parser, token, QWIR_E_NOT_FOUND,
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
            return txt_error_at(parser, token, QWIR_E_NOT_FOUND, "block $%s is not declared",
                                name);
        }
        block = parser->blocks[block_index];
        length = block.size;
        if (txt_current(parser)->kind == TT_LBRACKET) {
            txt_advance(parser);
            if (txt_current(parser)->kind != TT_NUMBER) {
                return txt_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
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
                return txt_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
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
                return txt_error_at(parser, token, QWIR_E_DANGLING,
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
        return txt_error_at(parser, first, QWIR_E_SYNTAX,
                            "unexpected identifier in value; expected a literal or reference");
    default:
        return txt_error_at(parser, first, QWIR_E_SYNTAX, "expected a value");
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
        return txt_error_at(parser, name_token, QWIR_E_DUPLICATE, "block $%s is declared twice",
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
        return txt_error_at(parser, keyword, status, "allocation failed while declaring block");
    }
    name_copy = qwir__strdup(parser->context, name, &status);
    if (name_copy == NULL) {
        return txt_error_at(parser, keyword, status, "allocation failed while declaring block");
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
        return txt_error_at(parser, alias_token, QWIR_E_DUPLICATE,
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
        return txt_error_at(parser, target_token, QWIR_E_SYNTAX,
                            "imported module name is not a dotted identifier");
    }
    target_index = txt_find_module(parser, target_text, target_size);
    if (target_index == UINT32_MAX || target_index >= parser->current_module) {
        qwir__free(parser->context, target_text);
        return txt_error_at(parser, target_token, QWIR_E_NOT_FOUND,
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
        return txt_error_at(parser, keyword, status, "allocation failed while importing module");
    }
    alias_copy = qwir__strdup(parser->context, alias, &status);
    if (alias_copy == NULL) {
        return txt_error_at(parser, keyword, status, "allocation failed while importing module");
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
            return txt_error_at(parser, name_token, QWIR_E_DUPLICATE,
                                "symbol @%s is exported twice", name);
        }
        if (!txt_find_object(parser, module->name, name, strlen(name), NULL, NULL)) {
            return txt_error_at(parser, name_token, QWIR_E_NOT_FOUND,
                                "cannot export undeclared symbol @%s", name);
        }
        status = qwir__reserve_array(parser->context, (void **)&module->exports,
                                     &module->export_capacity, module->export_count + 1,
                                     sizeof(char *));
        if (status != QWIR_OK) {
            return txt_error_at(parser, keyword, status, "allocation failed while exporting");
        }
        name_copy = qwir__strdup(parser->context, name, &status);
        if (name_copy == NULL) {
            return txt_error_at(parser, keyword, status, "allocation failed while exporting");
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
        return txt_error_at(parser, start, QWIR_E_NOT_FOUND,
                            "object @%s was not declared in the module prescan", name);
    }
    if (txt_expect(parser, TT_COLON, "':' after object symbol", NULL) != QWIR_OK ||
        txt_parse_type(parser, &type) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    if (type != existing_type) {
        return txt_error_at(parser, name_token, QWIR_E_TYPE_MISMATCH,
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
            return txt_error_at(parser, item, QWIR_E_SYNTAX,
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
                return txt_error_at(parser, item, QWIR_E_NOT_FOUND,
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
        return txt_error_at(parser, name_token, QWIR_E_DUPLICATE,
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
        return txt_error_at(parser, start, QWIR_E_NOT_FOUND, "new operation value is missing");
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
                        return txt_error_at(parser, key_token, QWIR_E_DUPLICATE,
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
        return txt_error_at(parser, start, status, "allocation failed while recording operation");
    }
    name_copy = qwir__strdup(parser->context, name, &status);
    if (name_copy == NULL) {
        return txt_error_at(parser, start, status, "allocation failed while recording operation");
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
        return txt_error_at(parser, keyword, QWIR_E_DUPLICATE, "module %s is declared twice",
                            name);
    }
    if (txt_expect(parser, TT_LBRACE, "'{' after module name", NULL) != QWIR_OK) {
        return parser->context->diagnostic.code;
    }
    status = qwir__reserve_array(parser->context, (void **)&parser->modules,
                                 &parser->module_capacity, parser->module_count + 1,
                                 sizeof(TextModuleInfo));
    if (status != QWIR_OK) {
        return txt_error_at(parser, keyword, status, "allocation failed while declaring module");
    }
    name_copy = qwir__strndup(parser->context, name, name_length, &status);
    if (name_copy == NULL) {
        return txt_error_at(parser, keyword, status, "allocation failed while declaring module");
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
            return txt_error_at(parser, token, QWIR_E_SYNTAX,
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
            return txt_error_at(parser, token, QWIR_E_SYNTAX,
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
        return txt_error_at(parser, token, QWIR_E_VERSION,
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
        return txt_error_at(parser, txt_current(parser), QWIR_E_SYNTAX,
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
    status = txt_tokenize(&parser);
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

/* ------------------------------ text writer ------------------------------ */

typedef struct TextBuffer {
    QwirContext *context;
    char *data;
    size_t size;
    size_t capacity;
} TextBuffer;

typedef struct TextWriterModule {
    const char *name;
} TextWriterModule;

typedef struct TextWriter {
    QwirContext *context;
    const QwirSnapshot *snapshot;
    TextBuffer buffer;
    TextWriterModule *modules;
    uint32_t module_count;
    uint32_t module_capacity;
} TextWriter;

static QwirStatus text_buffer_reserve(TextBuffer *buffer, size_t extra)
{
    size_t needed;
    size_t new_capacity;
    char *replacement;
    QwirStatus status;

    if (extra > SIZE_MAX - buffer->size - 1) {
        return qwir__diag(buffer->context, QWIR_E_OVERFLOW,
                          "encoded text size exceeds addressable memory");
    }
    needed = buffer->size + extra + 1;
    if (needed <= buffer->capacity) {
        return QWIR_OK;
    }
    new_capacity = buffer->capacity != 0 ? buffer->capacity : 256u;
    while (new_capacity < needed) {
        if (new_capacity > SIZE_MAX / 2) {
            new_capacity = needed;
            break;
        }
        new_capacity *= 2;
    }
    if (new_capacity < needed) {
        return qwir__diag(buffer->context, QWIR_E_OVERFLOW,
                          "encoded text size exceeds addressable memory");
    }
    replacement = (char *)qwir__realloc(buffer->context, buffer->data, buffer->capacity,
                                        new_capacity, &status);
    if (replacement == NULL) {
        return qwir__diag(buffer->context, status,
                          "allocation failed while building encoded text");
    }
    buffer->data = replacement;
    buffer->capacity = new_capacity;
    return QWIR_OK;
}

static QwirStatus text_buffer_append(TextBuffer *buffer, const char *data, size_t size)
{
    QwirStatus status;
    if (size == 0) {
        return QWIR_OK;
    }
    status = text_buffer_reserve(buffer, size);
    if (status != QWIR_OK) {
        return status;
    }
    memcpy(buffer->data + buffer->size, data, size);
    buffer->size += size;
    return QWIR_OK;
}

static QwirStatus text_buffer_text(TextBuffer *buffer, const char *text)
{
    return text_buffer_append(buffer, text, strlen(text));
}

static QwirStatus text_buffer_format(TextBuffer *buffer, const char *format, ...)
{
    char small[128];
    char *large = NULL;
    va_list arguments;
    va_list copy;
    int needed;
    QwirStatus status;

    va_start(arguments, format);
    va_copy(copy, arguments);
    needed = vsnprintf(small, sizeof(small), format, arguments);
    va_end(arguments);
    if (needed < 0) {
        va_end(copy);
        return qwir__diag(buffer->context, QWIR_E_INVALID_ARGUMENT,
                          "text formatting failed");
    }
    if ((size_t)needed < sizeof(small)) {
        va_end(copy);
        return text_buffer_append(buffer, small, (size_t)needed);
    }
    large = (char *)qwir__alloc(buffer->context, (size_t)needed + 1, &status);
    if (large == NULL) {
        va_end(copy);
        return qwir__diag(buffer->context, status,
                          "allocation failed while building encoded text");
    }
    (void)vsnprintf(large, (size_t)needed + 1, format, copy);
    va_end(copy);
    status = text_buffer_append(buffer, large, (size_t)needed);
    qwir__free(buffer->context, large);
    return status;
}

static uint32_t text_writer_module_index(const TextWriter *writer, const char *name)
{
    uint32_t index;
    for (index = 0; index < writer->module_count; index++) {
        if (strcmp(writer->modules[index].name, name) == 0) {
            return index;
        }
    }
    return UINT32_MAX;
}

static QwirStatus text_writer_add_module(TextWriter *writer, const char *name)
{
    QwirStatus status;
    uint32_t index;
    if (text_writer_module_index(writer, name) != UINT32_MAX) {
        return QWIR_OK;
    }
    status = qwir__reserve_array(writer->context, (void **)&writer->modules,
                                 &writer->module_capacity, writer->module_count + 1,
                                 sizeof(TextWriterModule));
    if (status != QWIR_OK) {
        return qwir__diag(writer->context, status,
                          "allocation failed while listing text modules");
    }
    index = writer->module_count;
    writer->modules[index].name = name;
    writer->module_count++;
    return QWIR_OK;
}

static QwirStatus text_writer_collect_modules(TextWriter *writer)
{
    uint32_t index;
    QwirStatus status;
    for (index = 0; index < writer->snapshot->state.object_count; index++) {
        status = text_writer_add_module(writer, writer->snapshot->state.objects[index].module);
        if (status != QWIR_OK) {
            return status;
        }
    }
    for (index = 0; index < writer->snapshot->state.operation_count; index++) {
        status = text_writer_add_module(writer,
                                        writer->snapshot->state.operations[index].module);
        if (status != QWIR_OK) {
            return status;
        }
    }
    return QWIR_OK;
}

static bool text_writer_value_obj_depends(const TextWriter *writer, const QwirValue *value,
                                           const char *target_module)
{
    const QwirObjectRecord *target;
    if (value->kind != QWIR_VALUE_OBJECT_REF) {
        return false;
    }
    target = qwir__object_find(&writer->snapshot->state, value->as.object, NULL);
    return target != NULL && strcmp(target->module, target_module) == 0;
}

static bool text_writer_module_depends_on(const TextWriter *writer, uint32_t source_index,
                                           uint32_t target_index)
{
    const QwirState *state = &writer->snapshot->state;
    const char *source = writer->modules[source_index].name;
    const char *target = writer->modules[target_index].name;
    uint32_t index;
    uint32_t inner;

    if (source_index == target_index) {
        return false;
    }
    for (index = 0; index < state->object_count; index++) {
        const QwirObjectRecord *object = &state->objects[index];
        if (strcmp(object->module, source) != 0) {
            continue;
        }
        for (inner = 0; inner < object->property_count; inner++) {
            if (text_writer_value_obj_depends(writer, &object->properties[inner].value, target)) {
                return true;
            }
        }
    }
    for (index = 0; index < state->edge_count; index++) {
        const QwirEdgeRecord *edge = &state->edges[index];
        const QwirObjectRecord *edge_source = qwir__object_find(state, edge->source, NULL);
        const QwirObjectRecord *edge_target = qwir__object_find(state, edge->target, NULL);
        if (edge_source != NULL && edge_target != NULL &&
            strcmp(edge_source->module, source) == 0 &&
            strcmp(edge_target->module, target) == 0) {
            return true;
        }
    }
    for (index = 0; index < state->operation_count; index++) {
        const QwirOperationRecord *operation = &state->operations[index];
        if (strcmp(operation->module, source) != 0) {
            continue;
        }
        for (inner = 0; inner < operation->input_count; inner++) {
            if (text_writer_value_obj_depends(writer, &operation->inputs[inner], target)) {
                return true;
            }
        }
        for (inner = 0; inner < operation->parameter_count; inner++) {
            if (text_writer_value_obj_depends(writer, &operation->parameters[inner].value,
                                              target)) {
                return true;
            }
        }
    }
    return false;
}

static QwirStatus text_writer_order_modules(TextWriter *writer, uint32_t **out_order)
{
    uint32_t count = writer->module_count;
    uint32_t *storage;
    uint32_t *indegree;
    uint32_t *queue;
    uint32_t *order = NULL;
    uint32_t queue_begin = 0;
    uint32_t queue_end = 0;
    uint32_t index;
    uint32_t other;
    QwirStatus status;

    *out_order = NULL;
    if (count == 0) {
        return QWIR_OK;
    }
    storage = (uint32_t *)qwir__alloc_zero(writer->context, (size_t)count * 2 * sizeof(uint32_t),
                                           &status);
    if (storage == NULL) {
        return qwir__diag(writer->context, status,
                          "allocation failed while ordering text modules");
    }
    indegree = storage;
    queue = storage + count;
    for (index = 0; index < count; index++) {
        for (other = 0; other < count; other++) {
            if (text_writer_module_depends_on(writer, index, other)) {
                indegree[index]++;
            }
        }
        if (indegree[index] == 0) {
            queue[queue_end++] = index;
        }
    }
    while (queue_begin < queue_end) {
        uint32_t current = queue[queue_begin++];
        for (index = 0; index < count; index++) {
            if (index != current && indegree[index] != 0 &&
                text_writer_module_depends_on(writer, index, current)) {
                indegree[index]--;
                if (indegree[index] == 0) {
                    queue[queue_end++] = index;
                }
            }
        }
    }
    if (queue_end != count) {
        qwir__free(writer->context, storage);
        return qwir__diag(writer->context, QWIR_E_CYCLE,
                          "text prototype v0.1 cannot encode cyclic cross-module imports");
    }
    order = (uint32_t *)qwir__alloc(writer->context, (size_t)count * sizeof(uint32_t), &status);
    if (order == NULL) {
        qwir__free(writer->context, storage);
        return qwir__diag(writer->context, status,
                          "allocation failed while ordering text modules");
    }
    memcpy(order, queue, (size_t)count * sizeof(uint32_t));
    qwir__free(writer->context, storage);
    *out_order = order;
    return QWIR_OK;
}

static QwirStatus text_writer_append_char(TextBuffer *buffer, char character)
{
    return text_buffer_append(buffer, &character, 1);
}

static const char *text_writer_object_symbol(const TextWriter *writer,
                                             const QwirObjectRecord *object, char *buffer,
                                             size_t capacity)
{
    char base[48];
    size_t base_length;
    size_t prefix;

    if (object->symbol != NULL) {
        return object->symbol;
    }
    if (snprintf(base, sizeof(base), "_o%llu", (unsigned long long)object->id) < 0) {
        return NULL;
    }
    base_length = strlen(base);
    for (prefix = 0; prefix + base_length < capacity; prefix++) {
        uint32_t index;
        bool collision = false;
        if (prefix + base_length >= capacity) {
            return NULL;
        }
        if (prefix != 0) {
            memset(buffer, '_', prefix);
        }
        memcpy(buffer + prefix, base, base_length + 1);
        for (index = 0; index < writer->snapshot->state.object_count; index++) {
            const QwirObjectRecord *other = &writer->snapshot->state.objects[index];
            if (other->symbol != NULL && strcmp(other->module, object->module) == 0 &&
                strcmp(other->symbol, buffer) == 0) {
                collision = true;
                break;
            }
        }
        if (!collision) {
            return buffer;
        }
    }
    return NULL;
}

static QwirStatus text_writer_write_type(TextWriter *writer, QwirTypeId type)
{
    const char *builtin = qwir__builtin_name(type);
    const QwirTypeRecord *record;
    if (builtin != NULL) {
        return text_buffer_text(&writer->buffer, builtin);
    }
    record = qwir__type_record(writer->context, type);
    if (record == NULL) {
        return qwir__diag(writer->context, QWIR_E_TYPE_MISMATCH,
                          "cannot encode an unknown type id %u", type);
    }
    return text_buffer_format(&writer->buffer, "%s:%s@%u", record->namespace_name, record->name,
                              record->version);
}

static QwirStatus text_writer_write_object_ref(TextWriter *writer, uint32_t current_module,
                                               const QwirObjectRecord *target)
{
    char symbol_buffer[256];
    const char *symbol = text_writer_object_symbol(writer, target, symbol_buffer,
                                                    sizeof(symbol_buffer));
    uint32_t target_module;
    QwirStatus status;

    if (symbol == NULL) {
        return qwir__diag(writer->context, QWIR_E_LIMIT,
                          "cannot generate a unique text symbol for object %llu",
                          (unsigned long long)target->id);
    }
    target_module = text_writer_module_index(writer, target->module);
    if (target_module == UINT32_MAX) {
        return qwir__diag(writer->context, QWIR_E_NOT_FOUND,
                          "object module is missing from the text writer");
    }
    if (target_module == current_module) {
        status = text_writer_append_char(&writer->buffer, '@');
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, symbol);
        }
        return status;
    }
    status = text_buffer_format(&writer->buffer, "m%u:@", target_module + 1);
    if (status == QWIR_OK) {
        status = text_buffer_text(&writer->buffer, symbol);
    }
    return status;
}

static QwirStatus text_writer_append_float(TextWriter *writer, double value,
                                           const char *suffix, bool force_float_syntax)
{
    char number[64];
    int length;

    if (!qwir__finite(value)) {
        return qwir__diag(writer->context, QWIR_E_INVALID_ARGUMENT,
                          "non-finite numeric value cannot be encoded as text");
    }
    length = snprintf(number, sizeof(number), "%.17g", value);
    if (length < 0 || (size_t)length >= sizeof(number)) {
        return qwir__diag(writer->context, QWIR_E_OVERFLOW, "numeric formatting overflow");
    }
    if (force_float_syntax && strpbrk(number, ".eE") == NULL) {
        if ((size_t)length + 2 >= sizeof(number)) {
            return qwir__diag(writer->context, QWIR_E_OVERFLOW, "numeric formatting overflow");
        }
        number[length++] = '.';
        number[length++] = '0';
        number[length] = '\0';
    }
    if (text_buffer_append(&writer->buffer, number, (size_t)length) != QWIR_OK) {
        return writer->context->diagnostic.code;
    }
    return text_buffer_text(&writer->buffer, suffix);
}

static QwirStatus text_writer_write_string(TextWriter *writer, const char *data, size_t size)
{
    static const char hex[] = "0123456789abcdef";
    size_t index;
    QwirStatus status;

    status = text_writer_append_char(&writer->buffer, '"');
    for (index = 0; index < size && status == QWIR_OK; index++) {
        unsigned char character = (unsigned char)data[index];
        if (character == '"' || character == '\\') {
            char pair[2];
            pair[0] = '\\';
            pair[1] = (char)character;
            status = text_buffer_append(&writer->buffer, pair, 2);
        } else if (character == '\n') {
            status = text_buffer_text(&writer->buffer, "\\n");
        } else if (character == '\r') {
            status = text_buffer_text(&writer->buffer, "\\r");
        } else if (character == '\t') {
            status = text_buffer_text(&writer->buffer, "\\t");
        } else if (character < 0x20u || character == 0x7fu) {
            char escape[4] = { '\\', 'x', hex[(character >> 4) & 15u], hex[character & 15u] };
            status = text_buffer_append(&writer->buffer, escape, sizeof(escape));
        } else {
            status = text_writer_append_char(&writer->buffer, (char)character);
        }
    }
    if (status == QWIR_OK) {
        status = text_writer_append_char(&writer->buffer, '"');
    }
    return status;
}

static QwirStatus text_writer_write_hex_bytes(TextWriter *writer, const uint8_t *data,
                                              size_t size)
{
    static const char hex[] = "0123456789abcdef";
    size_t index;
    QwirStatus status = text_buffer_text(&writer->buffer, "hex \"");
    for (index = 0; index < size && status == QWIR_OK; index++) {
        char pair[2] = { hex[(data[index] >> 4) & 15u], hex[data[index] & 15u] };
        status = text_buffer_append(&writer->buffer, pair, 2);
    }
    if (status == QWIR_OK) {
        status = text_buffer_text(&writer->buffer, "\"");
    }
    return status;
}

static QwirStatus text_writer_write_value(TextWriter *writer, uint32_t current_module,
                                          const QwirValue *value)
{
    const QwirState *state = &writer->snapshot->state;
    char number[64];
    int length;

    switch (value->kind) {
    case QWIR_VALUE_BOOL:
        return text_buffer_text(&writer->buffer, value->as.boolean ? "true" : "false");
    case QWIR_VALUE_INT:
        length = snprintf(number, sizeof(number), "%lld", (long long)value->as.integer);
        if (length < 0 || (size_t)length >= sizeof(number)) {
            return qwir__diag(writer->context, QWIR_E_OVERFLOW, "integer formatting overflow");
        }
        return text_buffer_append(&writer->buffer, number, (size_t)length);
    case QWIR_VALUE_FLOAT:
        return text_writer_append_float(writer, value->as.number, "", true);
    case QWIR_VALUE_LENGTH:
        return text_writer_append_float(writer, value->as.number, "pt", false);
    case QWIR_VALUE_PIXELS:
        return text_writer_append_float(writer, value->as.number, "px", false);
    case QWIR_VALUE_ANGLE:
        return text_writer_append_float(writer, value->as.number, "deg", false);
    case QWIR_VALUE_DURATION:
        return text_writer_append_float(writer, value->as.number, "ms", false);
    case QWIR_VALUE_STRING:
        return text_writer_write_string(writer, value->as.string.data, value->as.string.size);
    case QWIR_VALUE_BYTES:
        return text_writer_write_hex_bytes(writer, value->as.bytes.data, value->as.bytes.size);
    case QWIR_VALUE_OBJECT_REF: {
        const QwirObjectRecord *target = qwir__object_find(state, value->as.object, NULL);
        if (target == NULL) {
            return qwir__diag(writer->context, QWIR_E_DANGLING,
                              "text encoder cannot resolve object reference %llu",
                              (unsigned long long)value->as.object);
        }
        return text_writer_write_object_ref(writer, current_module, target);
    }
    case QWIR_VALUE_VALUE_REF: {
        const QwirOperationRecord *operation = qwir__operation_find(state, value->as.value, NULL);
        uint32_t operation_module;
        if (operation == NULL) {
            return qwir__diag(writer->context, QWIR_E_DANGLING,
                              "text encoder cannot resolve operation value %llu",
                              (unsigned long long)value->as.value);
        }
        operation_module = text_writer_module_index(writer, operation->module);
        if (operation_module == UINT32_MAX || operation_module != current_module) {
            return qwir__diag(writer->context, QWIR_E_UNSUPPORTED,
                              "text prototype v0.1 cannot encode cross-module value references; "
                              "operation %llu belongs to another module",
                              (unsigned long long)operation->id);
        }
        return text_buffer_format(&writer->buffer, "%%v%llu",
                                  (unsigned long long)value->as.value);
    }
    case QWIR_VALUE_BLOCK_REF:
        return text_buffer_format(&writer->buffer, "$b%llu[%llu,%llu]",
                                  (unsigned long long)value->as.block.block,
                                  (unsigned long long)value->as.block.offset,
                                  (unsigned long long)value->as.block.length);
    default:
        return qwir__diag(writer->context, QWIR_E_TYPE_MISMATCH,
                          "cannot encode value with unknown kind %u",
                          (unsigned int)value->kind);
    }
}

static QwirStatus text_writer_emit_operations(TextWriter *writer, uint32_t module_index)
{
    const QwirState *state = &writer->snapshot->state;
    const char *module_name = writer->modules[module_index].name;
    uint32_t count = 0;
    uint32_t *filtered = NULL;
    uint32_t *storage = NULL;
    uint32_t *indegree;
    uint32_t *queue;
    uint32_t queue_begin = 0;
    uint32_t queue_end = 0;
    uint32_t processed = 0;
    uint32_t index;
    uint32_t inner;
    uint32_t other;
    QwirStatus status = QWIR_OK;

    for (index = 0; index < state->operation_count; index++) {
        if (strcmp(state->operations[index].module, module_name) == 0) {
            count++;
        }
    }
    if (count == 0) {
        return QWIR_OK;
    }
    filtered = (uint32_t *)qwir__alloc(writer->context, (size_t)count * sizeof(uint32_t), &status);
    if (filtered == NULL) {
        return qwir__diag(writer->context, status,
                          "allocation failed while ordering operation values");
    }
    storage = (uint32_t *)qwir__alloc_zero(writer->context, (size_t)count * 2 * sizeof(uint32_t),
                                           &status);
    if (storage == NULL) {
        qwir__free(writer->context, filtered);
        return qwir__diag(writer->context, status,
                          "allocation failed while ordering operation values");
    }
    indegree = storage;
    queue = storage + count;
    count = 0;
    for (index = 0; index < state->operation_count; index++) {
        if (strcmp(state->operations[index].module, module_name) == 0) {
            filtered[count++] = index;
        }
    }
    for (index = 0; index < count; index++) {
        const QwirOperationRecord *operation = &state->operations[filtered[index]];
        for (inner = 0; inner < operation->input_count + operation->parameter_count; inner++) {
            const QwirValue *value = inner < operation->input_count
                                         ? &operation->inputs[inner]
                                         : &operation->parameters[inner - operation->input_count].value;
            uint32_t target_global;
            uint32_t dependency = UINT32_MAX;
            if (value->kind != QWIR_VALUE_VALUE_REF) {
                continue;
            }
            if (!qwir__operation_find(state, value->as.value, &target_global)) {
                status = qwir__diag(writer->context, QWIR_E_DANGLING,
                                    "operation value %llu refers to a missing value",
                                    (unsigned long long)value->as.value);
                goto finished;
            }
            if (strcmp(state->operations[target_global].module, module_name) != 0) {
                status = qwir__diag(writer->context, QWIR_E_UNSUPPORTED,
                                    "text prototype v0.1 cannot encode cross-module value references");
                goto finished;
            }
            for (other = 0; other < count; other++) {
                if (filtered[other] == target_global) {
                    dependency = other;
                    break;
                }
            }
            if (dependency == UINT32_MAX) {
                status = qwir__diag(writer->context, QWIR_E_DANGLING,
                                    "operation value dependency is missing");
                goto finished;
            }
            if (dependency == index) {
                status = qwir__diag(writer->context, QWIR_E_CYCLE,
                                    "operation %llu depends on itself",
                                    (unsigned long long)operation->id);
                goto finished;
            }
            indegree[index]++;
        }
    }
    for (index = 0; index < count; index++) {
        if (indegree[index] == 0) {
            queue[queue_end++] = index;
        }
    }
    while (queue_begin < queue_end) {
        uint32_t current = queue[queue_begin++];
        QwirValueId current_id = state->operations[filtered[current]].id;
        processed++;
        for (index = 0; index < count; index++) {
            const QwirOperationRecord *operation;
            if (indegree[index] == 0) {
                continue;
            }
            operation = &state->operations[filtered[index]];
            for (inner = 0; inner < operation->input_count + operation->parameter_count;
                 inner++) {
                const QwirValue *value =
                    inner < operation->input_count
                        ? &operation->inputs[inner]
                        : &operation->parameters[inner - operation->input_count].value;
                if (value->kind == QWIR_VALUE_VALUE_REF && value->as.value == current_id &&
                    indegree[index] > 0) {
                    indegree[index]--;
                    if (indegree[index] == 0) {
                        queue[queue_end++] = index;
                    }
                }
            }
        }
    }
    if (processed != count) {
        status = qwir__diag(writer->context, QWIR_E_CYCLE,
                            "operation value dependency graph contains a cycle");
        goto finished;
    }
    for (index = 0; index < count; index++) {
        const QwirOperationRecord *operation = &state->operations[filtered[queue[index]]];
        bool first = true;
        status = text_buffer_format(&writer->buffer, "  %%v%llu : ",
                                    (unsigned long long)operation->id);
        if (status == QWIR_OK) {
            status = text_writer_write_type(writer, operation->result_type);
        }
        if (status == QWIR_OK) {
            status = text_buffer_append(&writer->buffer, " = ", 3);
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, operation->name);
        }
        if (status == QWIR_OK) {
            status = text_writer_append_char(&writer->buffer, '(');
        }
        for (inner = 0; inner < operation->input_count && status == QWIR_OK; inner++) {
            if (!first) {
                status = text_buffer_text(&writer->buffer, ", ");
            }
            first = false;
            if (status == QWIR_OK) {
                status = text_writer_write_value(writer, module_index, &operation->inputs[inner]);
            }
        }
        for (inner = 0; inner < operation->parameter_count && status == QWIR_OK; inner++) {
            if (!first) {
                status = text_buffer_text(&writer->buffer, ", ");
            }
            first = false;
            if (status == QWIR_OK) {
                status = text_buffer_text(&writer->buffer, operation->parameters[inner].key);
            }
            if (status == QWIR_OK) {
                status = text_buffer_append(&writer->buffer, " = ", 3);
            }
            if (status == QWIR_OK) {
                status =
                    text_writer_write_value(writer, module_index, &operation->parameters[inner].value);
            }
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, ");\n");
        }
    }

finished:
    qwir__free(writer->context, storage);
    qwir__free(writer->context, filtered);
    return status;
}

static QwirStatus text_writer_emit_module(TextWriter *writer, uint32_t module_index,
                                          const uint32_t *order)
{
    const QwirState *state = &writer->snapshot->state;
    const char *module_name = writer->modules[module_index].name;
    char symbol_buffer[256];
    const char *symbol;
    uint32_t order_index;
    uint32_t index;
    uint32_t inner;
    bool first;
    QwirStatus status;

    status = text_buffer_append(&writer->buffer, "module ", 7);
    if (status == QWIR_OK) {
        status = text_buffer_text(&writer->buffer, module_name);
    }
    if (status == QWIR_OK) {
        status = text_buffer_text(&writer->buffer, " {\n");
    }
    for (order_index = 0; order_index < writer->module_count && status == QWIR_OK; order_index++) {
        uint32_t target = order[order_index];
        if (target != module_index &&
            text_writer_module_depends_on(writer, module_index, target)) {
            status = text_buffer_format(&writer->buffer, "  import m%u = \"%s\";\n", target + 1,
                                        writer->modules[target].name);
        }
    }
    first = true;
    for (index = 0; index < state->object_count && status == QWIR_OK; index++) {
        const QwirObjectRecord *object = &state->objects[index];
        if (strcmp(object->module, module_name) != 0) {
            continue;
        }
        symbol = text_writer_object_symbol(writer, object, symbol_buffer, sizeof(symbol_buffer));
        if (symbol == NULL) {
            status = qwir__diag(writer->context, QWIR_E_LIMIT,
                                "cannot generate a unique text symbol for object %llu",
                                (unsigned long long)object->id);
            break;
        }
        status = text_buffer_text(&writer->buffer, first ? "  export @" : ", @");
        first = false;
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, symbol);
        }
    }
    if (status == QWIR_OK && !first) {
        status = text_buffer_text(&writer->buffer, ";\n");
    }
    if (status == QWIR_OK) {
        status = text_writer_emit_operations(writer, module_index);
    }
    for (index = 0; index < state->object_count && status == QWIR_OK; index++) {
        const QwirObjectRecord *object = &state->objects[index];
        if (strcmp(object->module, module_name) != 0) {
            continue;
        }
        symbol = text_writer_object_symbol(writer, object, symbol_buffer, sizeof(symbol_buffer));
        if (symbol == NULL) {
            status = qwir__diag(writer->context, QWIR_E_LIMIT,
                                "cannot generate a unique text symbol for object %llu",
                                (unsigned long long)object->id);
            break;
        }
        status = text_buffer_append(&writer->buffer, "\n  @", 4);
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, symbol);
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, " : ");
        }
        if (status == QWIR_OK) {
            status = text_writer_write_type(writer, object->type);
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, " {\n");
        }
        for (inner = 0; inner < object->property_count && status == QWIR_OK; inner++) {
            const QwirPropertySlot *property = &object->properties[inner];
            status = text_buffer_text(&writer->buffer, "    ");
            if (status == QWIR_OK) {
                status = text_buffer_text(&writer->buffer, property->key);
            }
            if (status == QWIR_OK) {
                status = text_buffer_append(&writer->buffer, " = ", 3);
            }
            if (status == QWIR_OK) {
                status = text_writer_write_value(writer, module_index, &property->value);
            }
            if (status == QWIR_OK) {
                status = text_buffer_text(&writer->buffer, ";\n");
            }
        }
        for (inner = 0; inner < state->edge_count && status == QWIR_OK; inner++) {
            const QwirEdgeRecord *edge = &state->edges[inner];
            const QwirRelationRecord *relation;
            const QwirObjectRecord *target;
            if (edge->source != object->id) {
                continue;
            }
            relation = qwir__relation_record(writer->context, edge->relation);
            target = qwir__object_find(state, edge->target, NULL);
            if (relation == NULL || target == NULL) {
                status = qwir__diag(writer->context, QWIR_E_DANGLING,
                                    "cannot encode edge from object %llu",
                                    (unsigned long long)object->id);
                break;
            }
            status = text_buffer_append(&writer->buffer, "    link ", 9);
            if (status == QWIR_OK) {
                status = text_buffer_text(&writer->buffer, relation->name);
            }
            if (status == QWIR_OK) {
                status = text_buffer_append(&writer->buffer, " -> ", 4);
            }
            if (status == QWIR_OK) {
                status = text_writer_write_object_ref(writer, module_index, target);
            }
            if (status == QWIR_OK) {
                status = text_buffer_text(&writer->buffer, ";\n");
            }
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, "  }\n");
        }
    }
    if (status == QWIR_OK) {
        status = text_buffer_text(&writer->buffer, "}\n");
    }
    return status;
}

QwirStatus qwir_text_encode(QwirContext *context, const QwirSnapshot *snapshot, char **out_text,
                            size_t *out_size)
{
    TextWriter writer;
    QwirStatus status = QWIR_OK;
    uint32_t *order = NULL;
    uint32_t index;

    if (out_text != NULL) {
        *out_text = NULL;
    }
    if (out_size != NULL) {
        *out_size = 0;
    }
    if (context == NULL || snapshot == NULL || out_text == NULL || out_size == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "null argument to text_encode");
    }
    if (snapshot->context != context) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                          "snapshot belongs to a different context");
    }
    memset(&writer, 0, sizeof(writer));
    writer.context = context;
    writer.snapshot = snapshot;
    writer.buffer.context = context;

    status = text_writer_collect_modules(&writer);
    if (status == QWIR_OK) {
        status = text_writer_order_modules(&writer, &order);
    }
    if (status == QWIR_OK) {
        status = text_buffer_text(&writer.buffer, "qwir 0.1;\n");
    }
    for (index = 0; index < snapshot->state.block_count && status == QWIR_OK; index++) {
        const QwirBlockSlot *slot = &snapshot->state.blocks[index];
        status = text_buffer_format(&writer.buffer, "block $b%llu : ",
                                    (unsigned long long)slot->block->id);
        if (status == QWIR_OK) {
            status = text_writer_write_type(&writer, slot->block->type);
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer.buffer, " = ");
        }
        if (status == QWIR_OK) {
            status = text_writer_write_hex_bytes(&writer, slot->block->data, slot->block->size);
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer.buffer, ";\n");
        }
    }
    for (index = 0; index < writer.module_count && status == QWIR_OK; index++) {
        status = text_buffer_append(&writer.buffer, "\n", 1);
        if (status == QWIR_OK) {
            status = text_writer_emit_module(&writer, order[index], order);
        }
    }
    if (status == QWIR_OK) {
        status = text_buffer_reserve(&writer.buffer, 0);
    }
    if (status == QWIR_OK) {
        writer.buffer.data[writer.buffer.size] = '\0';
        *out_text = writer.buffer.data;
        *out_size = writer.buffer.size;
        writer.buffer.data = NULL;
    }
    qwir__free(context, order);
    qwir__free(context, writer.modules);
    qwir__free(context, writer.buffer.data);
    return status;
}
