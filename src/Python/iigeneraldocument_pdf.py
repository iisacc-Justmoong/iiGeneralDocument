"""Read detached PDF/FDF text notes through an explicitly selected SDK library."""

from __future__ import annotations

import ctypes
import os


class _Limits(ctypes.Structure):
    _fields_ = [(name, ctypes.c_size_t) for name in
                ("input_bytes", "objects", "pages", "notes", "text_bytes")]


class _Page(ctypes.Structure):
    _fields_ = [(name, ctypes.c_double) for name in ("x0", "y0", "x1", "y1", "user_unit")] + [
        ("clockwise_rotation", ctypes.c_int32)]


class _Note(ctypes.Structure):
    _fields_ = [("page_index", ctypes.c_size_t)] + [
        (name, ctypes.c_double) for name in ("x0", "y0", "x1", "y1")] + [
        ("has_color", ctypes.c_int32), ("color_argb", ctypes.c_uint32)]


def read_text_notes(data, *, library, limits=None):
    """Return owned page geometry and text notes from caller-supplied bytes.

    ``library`` is an explicit iiGeneralDocumentPdf library path. Limits bound
    input bytes, source objects, pages, notes and total decoded UTF-8 bytes;
    source file access and any coordinate conversion belong to the caller.
    """
    raw=bytes(data)
    default={"input_bytes": 64*1024*1024, "objects": 1048576,
             "pages": 65536, "notes": 65536, "text_bytes": 64*1024*1024}
    if limits is not None:
        if not isinstance(limits,dict) or set(limits)!=set(default):
            raise ValueError("Limits must provide input_bytes, objects, pages, notes and text_bytes")
        default=dict(limits)
    if any(isinstance(value,bool) or not isinstance(value,int) or value<0 or value>ctypes.c_size_t(-1).value
           for value in default.values()):
        raise ValueError("Note limits must be nonnegative size values")
    # Resolve an explicitly selected symlink before handing it to the loader.
    # Otherwise macOS can choose an older same-named SDK from its search path.
    native=ctypes.CDLL(os.path.realpath(os.fspath(library)))
    pointer=ctypes.c_void_p
    byte_pointer=ctypes.POINTER(ctypes.c_uint8)
    char_pointer=ctypes.POINTER(ctypes.c_char)
    size_pointer=ctypes.POINTER(ctypes.c_size_t)
    declarations={
        "iig_pdf_text_notes_read": ([byte_pointer,ctypes.c_size_t,ctypes.POINTER(_Limits),char_pointer,ctypes.c_size_t,size_pointer],pointer),
        "iig_pdf_text_notes_destroy": ([pointer],None),
        "iig_pdf_text_notes_counts": ([pointer,ctypes.POINTER(ctypes.c_int),size_pointer,size_pointer],ctypes.c_int),
        "iig_pdf_text_notes_page": ([pointer,ctypes.c_size_t,ctypes.POINTER(_Page)],ctypes.c_int),
        "iig_pdf_text_notes_item": ([pointer,ctypes.c_size_t,ctypes.POINTER(_Note),char_pointer,ctypes.c_size_t,size_pointer,
                                      char_pointer,ctypes.c_size_t,size_pointer],ctypes.c_int),
    }
    for name,(arguments,result) in declarations.items():
        function=getattr(native,name);function.argtypes=arguments;function.restype=result
    payload=(ctypes.c_uint8*len(raw)).from_buffer_copy(raw)
    policy=_Limits(*(default[name] for name,_ in _Limits._fields_))
    message=ctypes.create_string_buffer(4096);required=ctypes.c_size_t()
    handle=native.iig_pdf_text_notes_read(payload,len(raw),ctypes.byref(policy),message,len(message),ctypes.byref(required))
    if not handle:
        length=min(required.value,len(message))
        raise ValueError(bytes(message.raw[:length]).decode("utf-8",errors="replace"))
    try:
        is_fdf=ctypes.c_int();page_count=ctypes.c_size_t();note_count=ctypes.c_size_t()
        if not native.iig_pdf_text_notes_counts(handle,ctypes.byref(is_fdf),ctypes.byref(page_count),ctypes.byref(note_count)):
            raise RuntimeError("Cannot inspect note source")
        pages=[]
        for index in range(page_count.value):
            page=_Page()
            if not native.iig_pdf_text_notes_page(handle,index,ctypes.byref(page)):
                raise RuntimeError("Cannot inspect note page")
            pages.append({"crop_box": [page.x0,page.y0,page.x1,page.y1],
                          "clockwise_rotation": page.clockwise_rotation,"user_unit": page.user_unit})
        notes=[]
        for index in range(note_count.value):
            item=_Note();text_size=ctypes.c_size_t();author_size=ctypes.c_size_t()
            if not native.iig_pdf_text_notes_item(handle,index,ctypes.byref(item),None,0,ctypes.byref(text_size),
                                                  None,0,ctypes.byref(author_size)):
                raise RuntimeError("Cannot inspect text note")
            text=(ctypes.c_char*text_size.value)();author=(ctypes.c_char*author_size.value)()
            if not native.iig_pdf_text_notes_item(handle,index,ctypes.byref(item),text,len(text),ctypes.byref(text_size),
                                                  author,len(author),ctypes.byref(author_size)):
                raise RuntimeError("Cannot copy text note")
            notes.append({"page_index":item.page_index,"rectangle":[item.x0,item.y0,item.x1,item.y1],
                          "text":bytes(text).decode("utf-8"),"author":bytes(author).decode("utf-8"),
                          "color_argb":item.color_argb if item.has_color else None})
        return {"is_fdf":bool(is_fdf.value),"pages":pages,"notes":notes}
    finally:
        native.iig_pdf_text_notes_destroy(handle)
