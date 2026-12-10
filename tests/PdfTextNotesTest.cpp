#include <iiGeneralDocument/Pdf/Objects.h>

#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace ii::document::pdf;
namespace {
void require(bool condition,const char *message) {if (!condition) throw std::runtime_error(message);}
std::span<const std::byte> bytes(std::string_view value) {
    return {reinterpret_cast<const std::byte*>(value.data()),value.size()};
}
std::string pdf() {
    const std::vector<std::string> objects{
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 80] /CropBox [10 20 90 70] /Rotate 90 /UserUnit 2 /Annots [4 0 R] >>",
        "<< /Type /Annot /Subtype /Text /Rect [20 30 30 40] /Contents (Review) /T (Author) /C [1 .5 0] >>"};
    std::string result="%PDF-1.7\n";std::vector<std::size_t> offsets;
    for (std::size_t i=0;i<objects.size();++i) {
        offsets.push_back(result.size());
        result+=std::to_string(i+1)+" 0 obj\n"+objects[i]+"\nendobj\n";
    }
    const auto xref=result.size();std::ostringstream table;
    table<<"xref\n0 "<<(objects.size()+1)<<"\n0000000000 65535 f \n";
    for (auto offset:offsets) table<<std::setw(10)<<std::setfill('0')<<offset<<" 00000 n \n";
    table<<"trailer\n<< /Size "<<(objects.size()+1)<<" /Root 1 0 R >>\nstartxref\n"<<xref<<"\n%%EOF\n";
    return result+table.str();
}
std::string fdf() {
    return "%FDF-1.2\n"
           "1 0 obj\n<< /FDF << /Annots [2 0 R] >> >>\nendobj\n"
           "2 0 obj\n<< /Type /Annot /Subtype /Text /Page 0 /Rect [10 20 30 40] "
           "/Contents <FEFFAC80D1A0> /T (Reviewer) /C [0.25] >>\nendobj\n"
           "trailer\n<< /Root 1 0 R >>\n%%EOF\n";
}
void check() {
    const auto source=pdf();const auto result=readTextNotes(bytes(source));
    require(result && !result->isFdf && result->pages.size()==1 && result->notes.size()==1,
            "Cannot read PDF text notes");
    require(result->pages[0].clockwiseRotation==90 && result->pages[0].userUnit==2 &&
            result->pages[0].cropBox.x0==10 && result->notes[0].rectangle.y1==40 &&
            result->notes[0].text=="Review" && result->notes[0].author=="Author" &&
            result->notes[0].iconArgb==0xffff8000U,"PDF note metadata was not preserved");
    const auto sourceFdf=fdf();const auto imported=readTextNotes(bytes(sourceFdf));
    require(imported && imported->isFdf && imported->pages.empty() && imported->notes.size()==1 &&
            imported->notes[0].pageIndex==0 && imported->notes[0].text=="검토" &&
            imported->notes[0].iconArgb==0xff404040U,"Standard FDF notes without xref were not read");
    auto limited=TextNoteLimits{};limited.maximumNotes=0;
    require(!readTextNotes(bytes(sourceFdf),limited),"Note count limit was ignored");
    limited=TextNoteLimits{};limited.maximumInputBytes=sourceFdf.size()-1;
    require(!readTextNotes(bytes(sourceFdf),limited),"Input byte limit was ignored");
    auto badPage=sourceFdf;const auto page=badPage.find("/Page 0");
    badPage.replace(page,7,"/Page -1");
    require(!readTextNotes(bytes(badPage)),"A negative FDF page was accepted");
    auto duplicate=sourceFdf;duplicate.insert(duplicate.find("trailer"),"2 0 obj\nnull\nendobj\n");
    require(!readTextNotes(bytes(duplicate)),"Duplicate FDF object identities were accepted");
    auto stream=sourceFdf;stream.insert(stream.find("trailer"),"3 0 obj\n<< /Length 3 >>\nstream\nabc\nendstream\nendobj\n");
    require(bool(readTextNotes(bytes(stream))),"An unrelated direct-length FDF stream was rejected");
    auto indirect=sourceFdf;indirect.insert(indirect.find("trailer"),"3 0 obj\n<< /Length 4 0 R >>\nstream\nabc\nendstream\nendobj\n");
    require(!readTextNotes(bytes(indirect)),"An unsupported indirect FDF stream length was guessed");
}
} // namespace
int main() try {check();std::cout<<"PDF_TEXT_NOTES_OK\n";return 0;}
catch (const std::exception &error) {std::cerr<<error.what()<<'\n';return 1;}
