#pragma once
#include "ass_graphics.h"
#ifdef __cplusplus
extern "C" {
#endif
enum ag_transcript_flags { AG_TRANSCRIPT_FOLLOW_END = 1, AG_TRANSCRIPT_DEFER_SELECTION = 2 };
enum ag_transcript_character_flags { AG_TRANSCRIPT_ITALIC = 1 };
/* Offsets are in the supplied canonical CRLF UTF-16 text, not native Rich Edit positions.
   NUL, lone CR/LF, VT/FF/NEL/LS/PS and malformed UTF-16 are rejected. Normalize line
   separators before calculating ranges. Successful loading preserves literal text. */
typedef struct ag_transcript_character {
    uint32_t start, length;
    float size_points; /* 0 = configured default; otherwise [1,1000] typographic points. */
    uint32_t flags;
} ag_transcript_character;
typedef struct ag_transcript_paragraph {
    uint32_t start, length; /* Exactly one full paragraph, including CRLF when present. */
    uint32_t alignment; /* 0 left, 1 right. */
    uint32_t reserved;
} ag_transcript_paragraph;
typedef struct ag_transcript_document {
    uint32_t size, text_length;
    const wchar_t *text; /* Borrowed literal text, explicit UTF-16 length, no embedded NUL. */
    const ag_transcript_character *characters;
    uint32_t character_count, paragraph_count;
    const ag_transcript_paragraph *paragraphs;
    uint32_t flags, reserved;
} ag_transcript_document;
typedef struct ag_transcript_view {
    uint32_t size, selection_start, selection_end, anchor;
    float anchor_offset_dips; /* Anchor's client y coordinate; can be slightly negative. */
    uint32_t reserved;
} ag_transcript_view;
/* UI thread only. Return 1 means deferred without retaining inputs or changing the control.
   Invalid input is rejected before mutation. Native resource failures are reported. */
AG_API ag_result ag_transcript_set(ag_handle control, const ag_transcript_document *document);
AG_API ag_result ag_transcript_view_get(ag_handle control, ag_transcript_view *view);
AG_API ag_result ag_transcript_view_set(ag_handle control, const ag_transcript_view *view);
#ifdef __cplusplus
}
#endif
