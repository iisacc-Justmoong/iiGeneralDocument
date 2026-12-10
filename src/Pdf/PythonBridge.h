#pragma once

#include "iiGeneralDocument/PdfExport.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* This opaque value exclusively owns one detached note extraction result. */
typedef struct IigPdfTextNotes IigPdfTextNotes;
typedef struct IigPdfNoteLimits {
    size_t input_bytes, objects, pages, notes, text_bytes;
} IigPdfNoteLimits;
typedef struct IigPdfNotePage {
    double x0, y0, x1, y1, user_unit;
    int32_t clockwise_rotation;
} IigPdfNotePage;
typedef struct IigPdfNoteInfo {
    size_t page_index;
    double x0, y0, x1, y1;
    int32_t has_color;
    uint32_t color_argb;
} IigPdfNoteInfo;

/* Borrow bytes and explicit limits for this synchronous call. On failure the
   optional error buffer receives a truncated UTF-8 diagnostic, and required
   receives its full byte length. A successful handle is caller-owned. */
IIGENERALDOCUMENT_PDF_EXPORT IigPdfTextNotes *iig_pdf_text_notes_read(
    const uint8_t *,size_t,const IigPdfNoteLimits *,char *,size_t,size_t *);
IIGENERALDOCUMENT_PDF_EXPORT void iig_pdf_text_notes_destroy(IigPdfTextNotes *);
/* The handle is immutable; callers serialize destruction against all reads. */
IIGENERALDOCUMENT_PDF_EXPORT int iig_pdf_text_notes_counts(
    const IigPdfTextNotes *,int *,size_t *,size_t *);
IIGENERALDOCUMENT_PDF_EXPORT int iig_pdf_text_notes_page(
    const IigPdfTextNotes *,size_t,IigPdfNotePage *);
/* NULL text/author buffers query the required byte counts. On insufficient
   capacity, neither output buffer nor the note info is modified. */
IIGENERALDOCUMENT_PDF_EXPORT int iig_pdf_text_notes_item(
    const IigPdfTextNotes *,size_t,IigPdfNoteInfo *,char *,size_t,size_t *,char *,size_t,size_t *);

#ifdef __cplusplus
}
#endif
