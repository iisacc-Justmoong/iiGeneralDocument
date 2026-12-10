"""Read detached FDF annotations through the installed-style Python bridge."""
from pathlib import Path
import sys
import tempfile

sys.path.insert(0,sys.argv[2])
from iigeneraldocument_pdf import read_text_notes

source=(b"%FDF-1.2\n1 0 obj\n<< /FDF << /Annots [2 0 R] >> >>\nendobj\n"
        b"2 0 obj\n<< /Subtype /Text /Page 0 /Rect [10 20 30 40] /Contents (Hello) /T (Author) >>\nendobj\n"
        b"trailer\n<< /Root 1 0 R >>\n%%EOF\n")
result=read_text_notes(source,library=sys.argv[1])
assert result=={"is_fdf":True,"pages":[],"notes":[{"page_index":0,"rectangle":[10,20,30,40],
       "text":"Hello","author":"Author","color_argb":None}]}
if sys.platform != "win32":
    # An explicitly selected library must win over an older same-named SDK.
    with tempfile.TemporaryDirectory(dir=sys.argv[3]) as directory:
        alias=Path(directory)/"libiiGeneralDocumentPdf.dylib"
        alias.symlink_to(Path(sys.argv[1]).resolve())
        assert read_text_notes(source,library=alias)==result
limits={"input_bytes":len(source)-1,"objects":100,"pages":1,"notes":10,"text_bytes":100}
try:
    read_text_notes(source,library=sys.argv[1],limits=limits)
    raise AssertionError("The note input budget was ignored")
except ValueError:
    pass
print("PDF_TEXT_NOTES_PYTHON_OK")
