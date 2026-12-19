#ifndef QUIREWISE_IR_TEXT_INTERNAL_H
#define QUIREWISE_IR_TEXT_INTERNAL_H

#include "ir_internal.h"
#include <string.h>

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

static inline const TextToken *txt_peek(const TextParser *parser, uint32_t offset)
{
    uint32_t index = parser->cursor + offset;
    static const TextToken eof = { TT_EOF, 0, 0, 0, 0 };
    if (index >= parser->token_count) {
        return &eof;
    }
    return &parser->tokens[index];
}

static inline const TextToken *txt_current(const TextParser *parser)
{
    return txt_peek(parser, 0);
}

static inline const TextToken *txt_advance(TextParser *parser)
{
    const TextToken *token = txt_current(parser);
    if (parser->cursor + 1 < parser->token_count) {
        parser->cursor++;
    }
    return token;
}

static inline bool txt_token_is(const TextParser *parser, const TextToken *token, const char *word)
{
    size_t size = strlen(word);
    return token->kind == TT_IDENT && token->length == size &&
           memcmp(parser->input + token->start, word, size) == 0;
}

static inline bool txt_hex_digit(char character)
{
    return (character >= '0' && character <= '9') ||
           (character >= 'a' && character <= 'f') ||
           (character >= 'A' && character <= 'F');
}

QwirStatus qwir__text_error_at(TextParser *parser, const TextToken *token, QwirStatus status,
                               const char *format, ...);
QwirStatus qwir__text_tokenize(TextParser *parser);

#endif
