#include "text_internal.h"

#include <ctype.h>
#include <stdio.h>

QwirStatus qwir__text_error_at(TextParser *parser, const TextToken *token, QwirStatus status,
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

static QwirStatus txt_push_token(TextParser *parser, TextTokenKind kind, size_t start,
                                 size_t length, uint32_t line, uint32_t column)
{
    TextToken *token;
    QwirStatus status;

    status = qwir__reserve_array(parser->context, (void **)&parser->tokens,
                                 &parser->token_capacity, parser->token_count + 1,
                                 sizeof(TextToken));
    if (status != QWIR_OK) {
        return qwir__text_error_at(parser, txt_current(parser), status,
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

QwirStatus qwir__text_tokenize(TextParser *parser)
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
