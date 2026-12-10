#include "Pdf/PythonBridge.h"
#include "Pdf/Objects.h"

#include <algorithm>
#include <memory>
#include <new>
#include <string_view>

struct IigPdfTextNotes { ii::document::pdf::TextNotes value; };

namespace {
// Copy only bounded diagnostic bytes; output remains owned by the caller.
void diagnostic(std::string_view message,char *output,size_t capacity,size_t *required) noexcept
{
    if (required) *required=message.size();
    if (output && capacity) std::copy_n(message.data(),std::min(capacity,message.size()),output);
}
} // namespace

extern "C" {
IigPdfTextNotes *iig_pdf_text_notes_read(const uint8_t *bytes,size_t count,const IigPdfNoteLimits *limits,
                                         char *error,size_t capacity,size_t *required)
{
    try {
        if (!bytes || !count || !limits) {diagnostic("Invalid note source or limits",error,capacity,required);return nullptr;}
        const ii::document::pdf::TextNoteLimits policy{limits->input_bytes,limits->objects,limits->pages,
                                                      limits->notes,limits->text_bytes};
        auto result=ii::document::pdf::readTextNotes({reinterpret_cast<const std::byte*>(bytes),count},policy);
        if (!result) {diagnostic(result.error().message,error,capacity,required);return nullptr;}
        if (required) *required=0;
        return new IigPdfTextNotes{std::move(*result)};
    } catch (const std::bad_alloc &) {diagnostic("Insufficient memory for note import",error,capacity,required);}
      catch (...) {diagnostic("Cannot read the note source",error,capacity,required);}
    return nullptr;
}
void iig_pdf_text_notes_destroy(IigPdfTextNotes *value) {delete value;}
int iig_pdf_text_notes_counts(const IigPdfTextNotes *value,int *fdf,size_t *pages,size_t *notes)
{
    if (!value || !fdf || !pages || !notes) return 0;
    *fdf=value->value.isFdf ? 1 : 0;*pages=value->value.pages.size();*notes=value->value.notes.size();return 1;
}
int iig_pdf_text_notes_page(const IigPdfTextNotes *value,size_t index,IigPdfNotePage *output)
{
    if (!value || !output || index>=value->value.pages.size()) return 0;
    const auto &page=value->value.pages[index];const auto &box=page.cropBox;
    *output={box.x0,box.y0,box.x1,box.y1,page.userUnit,page.clockwiseRotation};return 1;
}
int iig_pdf_text_notes_item(const IigPdfTextNotes *value,size_t index,IigPdfNoteInfo *output,
                            char *text,size_t textCapacity,size_t *textRequired,
                            char *author,size_t authorCapacity,size_t *authorRequired)
{
    if (!value || index>=value->value.notes.size() || !textRequired || !authorRequired) return 0;
    const auto &note=value->value.notes[index];
    *textRequired=note.text.size();*authorRequired=note.author.size();
    if ((text && textCapacity<note.text.size()) || (author && authorCapacity<note.author.size())) return 0;
    if (text) std::copy(note.text.begin(),note.text.end(),text);
    if (author) std::copy(note.author.begin(),note.author.end(),author);
    if (output) *output={note.pageIndex,note.rectangle.x0,note.rectangle.y0,note.rectangle.x1,note.rectangle.y1,
                         note.iconArgb.has_value() ? 1 : 0,note.iconArgb.value_or(0)};
    return 1;
}
} // extern "C"
