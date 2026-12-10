// SPDX-License-Identifier: MIT
// Adapted from the iisacc-authored Acrobat engineering counterpart (MIT).
// The preserved MIT notice is in third_party/licenses/acrobat-counterpart/LICENSE.
#include "Pdf/Objects.h"
#include "Pdf/Private/TextValidation.h"
#include <qpdf/Buffer.hh>
#include <qpdf/BufferInputSource.hh>
#include <qpdf/Constants.h>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFAcroFormDocumentHelper.hh>
#include <qpdf/QPDFAnnotationObjectHelper.hh>
#include <qpdf/QPDFEFStreamObjectHelper.hh>
#include <qpdf/QPDFEmbeddedFileDocumentHelper.hh>
#include <qpdf/QPDFExc.hh>
#include <qpdf/QPDFFileSpecObjectHelper.hh>
#include <qpdf/QPDFFormFieldObjectHelper.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#include <qpdf/QPDFTokenizer.hh>
#include <qpdf/QPDFWriter.hh>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace ii::document::pdf {
namespace {
using Object = QPDFObjectHandle;
struct Snapshot {
    std::string version;
    std::vector<Page> pages;
    std::map<std::string,std::string> metadata;
    std::vector<FormField> fields;
    std::vector<Attachment> attachments;
    bool containsSignatures{};
    std::size_t signatureDictionaryCount{};
    bool needsAppearances{};
    bool hasXfa{};
    std::vector<std::string> warnings;
};
struct Failure { Error error; };
[[noreturn]] void fail(ErrorCode code, std::string message) {
    throw Failure{{code, std::move(message)}};
}
template<class T, class Fn> Result<T> guarded(Fn&& function) {
    try {
        if constexpr (std::is_void_v<T>) { function(); return {}; }
        else return function();
    } catch (const Failure& f) {
        return std::unexpected(f.error);
    } catch (const QPDFExc& e) {
        return std::unexpected(Error{
            e.getErrorCode() == qpdf_e_password ? ErrorCode::encryptedInput : ErrorCode::malformedPdf,
            e.what()});
    } catch (const std::exception& e) {
        return std::unexpected(Error{ErrorCode::backendFailure, e.what()});
    }
}
void validateUtf8(std::string_view value) {
    if (!detail::validPdfText(value))
        fail(ErrorCode::invalidInput, "Text must be valid UTF-8 without NUL and at most 1 MiB.");
}
void load(QPDF& q,std::span<const std::byte> bytes) {
    if(bytes.empty())fail(ErrorCode::invalidInput,"PDF bytes must be nonempty.");
    q.setSuppressWarnings(true);q.setAttemptRecovery(false);
    q.processMemoryFile("iiGeneralDocument.Pdf",reinterpret_cast<const char*>(bytes.data()),bytes.size());
    if(q.isEncrypted())fail(ErrorCode::encryptedInput,"Encrypted input is not supported by the native PDF object codec.");
}
bool signatureMarker(Object object) {
    if (!object.isDictionary()) return false;
    return object.hasKey("/ByteRange") ||
        (object.getKey("/Type").isNameAndEquals("/Sig") && !object.getKey("/Contents").isNull());
}
std::size_t signatures(QPDF& q) {
    std::size_t count{};
    std::set<QPDFObjGen> seen;
    for (auto object : q.getAllObjects()) {
        if (signatureMarker(object)) {
            ++count;
            if (object.isIndirect()) seen.insert(object.getObjGen());
        }
    }
    for (auto field : QPDFAcroFormDocumentHelper(q).getFormFields()) {
        auto value = field.getValue();
        if (field.getFieldType() == "/Sig" && !value.isNull() &&
            (!value.isIndirect() || !seen.contains(value.getObjGen()))) {
            ++count;
            if (value.isIndirect()) seen.insert(value.getObjGen());
        }
    }
    const auto perms = q.getRoot().getKey("/Perms");
    const auto docMdp = perms.isDictionary() ? perms.getKey("/DocMDP") : Object::newNull();
    if (!docMdp.isNull() && (!docMdp.isIndirect() || !seen.contains(docMdp.getObjGen()))) ++count;
    return count;
}
void mutableInput(QPDF& q) {
    if (signatures(q) != 0)
        fail(ErrorCode::signedInput, "Signed/ByteRange/DocMDP input is refused; signatures are not validated or rewritten.");
    auto acro = q.getRoot().getKey("/AcroForm");
    if (acro.isDictionary() && !acro.getKey("/XFA").isNull())
        fail(ErrorCode::unsupportedFeature, "Editing XFA documents is not supported.");
}
std::optional<Box> rectangle(Object a) {
    if (!a.isArray() || a.getArrayNItems() != 4) return std::nullopt;
    double values[4]{};
    for (int i = 0; i < 4; ++i) {
        if (!a.getArrayItem(i).getValueAsNumber(values[i]) || !std::isfinite(values[i])) return std::nullopt;
    }
    if (values[2] <= values[0] || values[3] <= values[1]) return std::nullopt;
    return Box{values[0], values[1], values[2], values[3]};
}
void validateBox(Box r) {
    if (!std::isfinite(r.x0) || !std::isfinite(r.y0) || !std::isfinite(r.x1) || !std::isfinite(r.y1) ||
        r.x1 <= r.x0 || r.y1 <= r.y0)
        fail(ErrorCode::invalidInput, "Box must contain four finite, increasing coordinates.");
}
int rotation(Object value) {
    if (value.isNull()) return 0;
    long long number{};
    if (!value.getValueAsInt(number) || number % 90 != 0)
        fail(ErrorCode::malformedPdf, "Page Rotate must be an integer multiple of 90.");
    return static_cast<int>((number % 360 + 360) % 360);
}
std::string text(Object value) {
    if (value.isString()) return value.getUTF8Value();
    if (value.isName()) return value.getName();
    if (value.isNull()) return {};
    if (value.isArray()) return "[array]";
    if (value.isDictionary()) return "[dictionary]";
    if (value.isStream()) return "[stream]";
    return value.unparse();
}
std::vector<std::string> warnings(QPDF& q) {
    std::vector<std::string> result;
    for (const auto& warning : q.getWarnings()) result.emplace_back(warning.what());
    return result;
}
Snapshot describe(QPDF& q) {
    Snapshot result;
    result.version = q.getPDFVersion();
    result.signatureDictionaryCount = signatures(q);
    result.containsSignatures = result.signatureDictionaryCount != 0;
    const auto info = q.getTrailer().getKey("/Info");
    if (info.isDictionary()) {
        for (const auto& key : info.getKeys()) {
            const auto value = info.getKey(key);
            if (value.isString()) result.metadata.emplace(key.substr(1), value.getUTF8Value());
        }
    }
    auto pages = QPDFPageDocumentHelper(q).getAllPages();
    result.pages.reserve(pages.size());
    for (std::size_t i = 0; i < pages.size(); ++i) {
        auto& source = pages[i];
        const auto media = rectangle(source.getMediaBox());
        const auto crop = rectangle(source.getCropBox());
        if (!media || !crop) fail(ErrorCode::malformedPdf, "Page box must contain four finite, increasing coordinates.");
        Page page;
        page.index = i;
        page.mediaBox = *media;
        page.cropBox = *crop;
        page.clockwiseRotation = rotation(source.getAttribute("/Rotate", false));
        const auto userUnit = source.getObjectHandle().getKey("/UserUnit");
        if (!userUnit.isNull() && (!userUnit.getValueAsNumber(page.userUnit) || !std::isfinite(page.userUnit) || page.userUnit <= 0))
            fail(ErrorCode::malformedPdf, "Page UserUnit must be positive and finite.");
        for (auto annotation : source.getAnnotations()) {
            const auto handle = annotation.getObjectHandle();
            page.annotations.push_back({annotation.getSubtype(), text(handle.getKey("/Contents")),
                rectangle(handle.getKey("/Rect")), text(handle.getKey("/T"))});
        }
        result.pages.push_back(std::move(page));
    }
    QPDFAcroFormDocumentHelper forms(q);
    result.needsAppearances = forms.getNeedAppearances();
    auto acro = q.getRoot().getKey("/AcroForm");
    result.hasXfa = acro.isDictionary() && !acro.getKey("/XFA").isNull();
    for (auto field : forms.getFormFields()) {
        const auto maximum = field.getInheritableFieldValue("/MaxLen");
        result.fields.push_back({field.getFullyQualifiedName(), field.getFieldType(), text(field.getValue()),
            static_cast<std::uint32_t>(field.getFlags()),
            maximum.isNull() ? std::nullopt : std::optional<int>{maximum.getIntValueAsInt()}});
    }
    for (const auto& [key, spec] : QPDFEmbeddedFileDocumentHelper(q).getEmbeddedFiles()) {
        Attachment attachment{key, spec->getFilename(), spec->getDescription(), {}, std::nullopt};
        const auto stream = spec->getEmbeddedFileStream();
        if (stream.isStream()) {
            QPDFEFStreamObjectHelper helper(stream);
            attachment.mimeType = helper.getSubtype();
            const auto params = stream.getDict().getKey("/Params");
            unsigned long long size{};
            if (params.isDictionary() && params.getKey("/Size").getValueAsUInt(size)) attachment.declaredSize = size;
        }
        result.attachments.push_back(std::move(attachment));
    }
    result.warnings = warnings(q);
    return result;
}
std::vector<std::size_t> selection(std::span<const std::size_t> requested,std::size_t count,bool emptyMeansAll) {
    std::vector<std::size_t> result;
    if(requested.empty()&&emptyMeansAll) {result.reserve(count);for(std::size_t i=0;i<count;++i)result.push_back(i);}
    else result.assign(requested.begin(),requested.end());
    if(result.empty())fail(ErrorCode::invalidInput,"At least one selected page is required.");
    for(auto index:result)if(index>=count)fail(ErrorCode::invalidInput,"Page indices are zero based and must exist.");
    return result;
}
void copyPage(QPDF& output, QPDF& input, const QPDFPageObjectHelper& page) {
    QPDFPageDocumentHelper destination(output);
    QPDFAcroFormDocumentHelper toForms(output);
    // Analyze existing fields before a copied widget becomes visible on a page.
    // Otherwise QPDF temporarily sees an orphan widget before we register it.
    (void)toForms.getFormFields();
    destination.addPage(page, false);
    auto copied = destination.getAllPages().back();
    QPDFAcroFormDocumentHelper fromForms(input);
    toForms.fixCopiedAnnotations(copied.getObjectHandle(), page.getObjectHandle(), fromForms);
}

template<class Verify>
Bytes serialize(QPDF& q,std::size_t expectedPages,Verify verify) {
    if (!q.getWarnings().empty())
        fail(ErrorCode::verificationFailed, "PDF assembly or editing produced backend warnings.");
    QPDFWriter writer(q);writer.setOutputMemory();writer.setDeterministicID(true);
    writer.setPreserveEncryption(false);writer.write();
    const auto buffer=writer.getBufferSharedPointer();
    Bytes bytes(buffer->getSize());
    std::copy_n(reinterpret_cast<const std::byte*>(buffer->getBuffer()),bytes.size(),bytes.begin());
    QPDF reopened;load(reopened,bytes);const auto state=describe(reopened);
    if(state.pages.size()!=expectedPages||state.containsSignatures||!state.warnings.empty()||!verify(state))
        fail(ErrorCode::verificationFailed,"Serialized PDF failed the object's postconditions.");
    return bytes;
}
bool always(const Snapshot&){return true;}
Document parsed(Bytes bytes) {
    auto result=Document::fromBytes(bytes);
    if(!result)throw Failure{result.error()};
    return std::move(*result);
}

// FDF uses PDF object syntax but need not contain an xref table or page tree.
// Scan its bounded object stream with QPDF's tokenizer, then append a private
// PDF catalog and cross-reference table in memory. Original object offsets stay
// unchanged and no referenced file or script is opened. Indirect stream
// lengths and incremental revisions are rejected rather than guessed.
std::string wrapFdf(std::span<const std::byte> bytes,const TextNoteLimits &limits)
{
    std::string source(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    if (!source.starts_with("%FDF-")) fail(ErrorCode::invalidInput,"FDF header is missing.");
    auto input=std::make_shared<BufferInputSource>("iiGeneralDocument.FDF",source);
    QPDFTokenizer tokenizer;tokenizer.allowEOF();
    const auto next=[&] {return tokenizer.readToken(input,"FDF structure",false,1024U*1024U);};
    const auto integer=[&](const QPDFTokenizer::Token &token) {
        std::uint64_t value{};const auto &raw=token.getValue();
        const auto converted=std::from_chars(raw.data(),raw.data()+raw.size(),value);
        if (!token.isInteger() || converted.ec!=std::errc{} || converted.ptr!=raw.data()+raw.size())
            fail(ErrorCode::malformedPdf,"Invalid FDF object integer.");
        return value;
    };
    QPDF context;context.emptyPDF();
    struct Position {std::uint64_t offset{},generation{};};
    std::map<std::uint64_t,Position> offsets;
    Object trailer;
    for (;;) {
        auto first=next();
        if (first.isWord("xref")) {
            std::uint64_t total=0;
            for (;;) {
                first=next();if (first.isWord("trailer")) break;
                const auto start=integer(first),count=integer(next());
                if (count>limits.maximumObjects || total>limits.maximumObjects-count ||
                    start>limits.maximumObjects || count>limits.maximumObjects-start)
                    fail(ErrorCode::invalidInput,"FDF cross-reference exceeds the configured limit.");
                total+=count;
                for (std::uint64_t i=0;i<count;++i) {
                    (void)integer(next());(void)integer(next());const auto state=next();
                    if (!state.isWord("n") && !state.isWord("f"))
                        fail(ErrorCode::malformedPdf,"Invalid FDF cross-reference entry.");
                }
            }
        }
        if (first.isWord("trailer")) {
            bool empty=false;trailer=Object::parse(input,"FDF trailer",tokenizer,empty,nullptr,&context);
            if (empty || !trailer.isDictionary()) fail(ErrorCode::malformedPdf,"FDF trailer is invalid.");
            break;
        }
        if (first.getType()==QPDFTokenizer::tt_eof) fail(ErrorCode::malformedPdf,"FDF trailer is missing.");
        const auto offset=input->getLastOffset();
        const auto id=integer(first),generation=integer(next());
        if (!next().isWord("obj") || id==0 || id>limits.maximumObjects || generation>65535 ||
            offset<0 || offsets.size()>=limits.maximumObjects || !offsets.emplace(id,Position{std::uint64_t(offset),generation}).second)
            fail(ErrorCode::malformedPdf,"FDF object identity or offset is invalid.");
        bool empty=false;auto object=Object::parse(input,"FDF object",tokenizer,empty,nullptr,&context);
        if (empty) fail(ErrorCode::malformedPdf,"FDF object is empty.");
        auto end=next();
        if (end.isWord("stream")) {
            auto length=object.getKey("/Length");long long amount{};
            if (!object.isDictionary() || length.isIndirect() || !length.getValueAsInt(amount) || amount<0)
                fail(ErrorCode::unsupportedFeature,"FDF streams require a direct length.");
            auto begin=static_cast<std::size_t>(input->tell());
            if (begin>=source.size()) fail(ErrorCode::malformedPdf,"FDF stream is truncated.");
            if (source[begin]=='\r') {++begin;if (begin<source.size() && source[begin]=='\n') ++begin;}
            else if (source[begin]=='\n') ++begin;
            else fail(ErrorCode::malformedPdf,"FDF stream has no line break.");
            if (static_cast<unsigned long long>(amount)>source.size()-begin)
                fail(ErrorCode::malformedPdf,"FDF stream exceeds the input.");
            input->seek(static_cast<qpdf_offset_t>(begin+static_cast<std::size_t>(amount)),SEEK_SET);
            if (!next().isWord("endstream")) fail(ErrorCode::malformedPdf,"FDF stream terminator is missing.");
            end=next();
        }
        if (!end.isWord("endobj")) fail(ErrorCode::malformedPdf,"FDF object terminator is missing.");
    }
    if (trailer.hasKey("/Encrypt") || trailer.hasKey("/Prev"))
        fail(ErrorCode::unsupportedFeature,"Encrypted or incremental FDF input is unsupported.");
    const auto root=trailer.getKey("/Root");
    if (!root.isIndirect()) fail(ErrorCode::unsupportedFeature,"FDF root must be an indirect object.");
    const auto original=root.getObjGen();
    const auto found=offsets.find(static_cast<std::uint64_t>(original.getObj()));
    if (original.getObj()<=0 || found==offsets.end() || found->second.generation!=static_cast<std::uint64_t>(original.getGen()))
        fail(ErrorCode::malformedPdf,"FDF root reference is invalid.");
    auto tail=next();
    if (tail.isWord("startxref")) {(void)integer(next());tail=next();}
    if (tail.getType()!=QPDFTokenizer::tt_eof)
        fail(ErrorCode::unsupportedFeature,"Incremental FDF input is unsupported.");
    const auto size=offsets.rbegin()->first+1;
    if (size>static_cast<unsigned long long>(std::numeric_limits<int>::max()-2))
        fail(ErrorCode::invalidInput,"FDF object identity is excessive.");
    source[1]='P';
    const auto catalogOffset=source.size()+1;
    std::ostringstream objects;objects.imbue(std::locale::classic());
    objects<<'\n'<<size<<" 0 obj\n<< /Type /Catalog /Pages "<<(size+1)<<" 0 R /FDFOriginal "
           <<original.getObj()<<' '<<original.getGen()<<" R >>\nendobj\n";
    const auto pageOffset=catalogOffset+objects.str().size()-1;
    objects<<(size+1)<<" 0 obj\n<< /Type /Pages /Kids [] /Count 0 >>\nendobj\n";
    const auto xrefOffset=source.size()+objects.str().size();
    objects<<"xref\n0 1\n0000000000 65535 f \n";
    for (const auto &[id,where]:offsets)
        objects<<id<<" 1\n"<<std::setw(10)<<std::setfill('0')<<where.offset<<' '
               <<std::setw(5)<<where.generation<<" n \n";
    objects<<size<<" 2\n"<<std::setw(10)<<std::setfill('0')<<catalogOffset<<" 00000 n \n"
           <<std::setw(10)<<pageOffset<<" 00000 n \ntrailer\n<< /Size "<<(size+2)<<" /Root "
           <<size<<" 0 R >>\nstartxref\n"<<xrefOffset<<"\n%%EOF\n";
    if (!objects || catalogOffset>9999999999ULL || pageOffset>9999999999ULL)
        fail(ErrorCode::invalidInput,"FDF wrapper exceeds its offset range.");
    source+=objects.str();return source;
}

std::optional<std::uint32_t> noteColor(Object value)
{
    if (value.isNull()) return std::nullopt;
    if (!value.isArray() || (value.getArrayNItems()!=1 && value.getArrayNItems()!=3))
        fail(ErrorCode::unsupportedFeature,"A note icon color must be grayscale or RGB.");
    double components[3]{};const auto count=value.getArrayNItems();
    for (int i=0;i<count;++i)
        if (!value.getArrayItem(i).getValueAsNumber(components[i]) || !std::isfinite(components[i]) ||
            components[i]<0 || components[i]>1)
            fail(ErrorCode::malformedPdf,"A note icon color is invalid.");
    if (count==1) components[1]=components[2]=components[0];
    const auto channel=[&](int i) {return static_cast<std::uint32_t>(std::lround(components[i]*255));};
    return 0xff000000U|(channel(0)<<16)|(channel(1)<<8)|channel(2);
}

void appendTextNote(TextNotes &result,Object value,std::size_t page,const TextNoteLimits &limits,std::size_t &totalText)
{
    if (!value.isDictionary()) fail(ErrorCode::malformedPdf,"An annotation must be a dictionary.");
    if (!value.getKey("/Subtype").isNameAndEquals("/Text")) return;
    if (result.notes.size()>=limits.maximumNotes) fail(ErrorCode::invalidInput,"Note count exceeds the configured limit.");
    const auto bounds=rectangle(value.getKey("/Rect"));
    if (!bounds) fail(ErrorCode::malformedPdf,"A text note must have a finite positive rectangle.");
    const auto stringValue=[&](const char *key) {
        auto item=value.getKey(key);
        if (item.isNull()) return std::string{};
        if (!item.isString()) fail(ErrorCode::malformedPdf,"A note text field must be a PDF string.");
        auto result=item.getUTF8Value();validateUtf8(result);
        if (result.size()>limits.maximumTextBytes || totalText>limits.maximumTextBytes-result.size())
            fail(ErrorCode::invalidInput,"Note text exceeds the configured limit.");
        totalText+=result.size();return result;
    };
    auto body=stringValue("/Contents"),author=stringValue("/T");
    result.notes.push_back({page,*bounds,std::move(body),std::move(author),noteColor(value.getKey("/C"))});
}
} // namespace

Result<TextNotes> readTextNotes(std::span<const std::byte> bytes,TextNoteLimits limits)
{
    return guarded<TextNotes>([&] {
        if (bytes.empty() || bytes.size()>limits.maximumInputBytes)
            fail(ErrorCode::invalidInput,"Note source exceeds the configured input limit.");
        const bool fdf=bytes.size()>=5 && std::equal(bytes.begin(),bytes.begin()+5,
            reinterpret_cast<const std::byte*>("%FDF-"));
        std::string wrapped;
        QPDF q;
        if (fdf) {
            wrapped=wrapFdf(bytes,limits);
            load(q,{reinterpret_cast<const std::byte*>(wrapped.data()),wrapped.size()});
        } else load(q,bytes);
        const auto objectCount=q.getXRefTable().size();
        if (objectCount>limits.maximumObjects && objectCount-limits.maximumObjects>(fdf ? 2U : 0U))
            fail(ErrorCode::invalidInput,"Note source object count exceeds the configured limit.");
        TextNotes result;result.isFdf=fdf;std::size_t totalText=0;
        if (fdf) {
            auto root=q.getRoot().getKey("/FDFOriginal");
            if (!root.isDictionary()) fail(ErrorCode::malformedPdf,"FDF root is not a dictionary.");
            auto dictionary=root.getKey("/FDF");
            if (!dictionary.isDictionary())
                fail(ErrorCode::malformedPdf,"FDF root does not contain an FDF dictionary.");
            auto annotations=dictionary.getKey("/Annots");
            if (annotations.isNull()) return result;
            if (!annotations.isArray() || std::size_t(annotations.getArrayNItems())>limits.maximumObjects)
                fail(ErrorCode::invalidInput,"FDF annotation collection is invalid or excessive.");
            for (int i=0;i<annotations.getArrayNItems();++i) {
                auto note=annotations.getArrayItem(i);
                if (!note.isDictionary()) fail(ErrorCode::malformedPdf,"FDF annotation is not a dictionary.");
                if (!note.getKey("/Subtype").isNameAndEquals("/Text")) continue;
                long long page{};
                if (!note.getKey("/Page").getValueAsInt(page) || page<0 ||
                    static_cast<unsigned long long>(page)>=limits.maximumPages)
                    fail(ErrorCode::invalidInput,"FDF note page is invalid or exceeds the configured limit.");
                appendTextNote(result,note,static_cast<std::size_t>(page),limits,totalText);
            }
            return result;
        }
        auto pages=QPDFPageDocumentHelper(q).getAllPages();
        if (pages.size()>limits.maximumPages) fail(ErrorCode::invalidInput,"PDF page count exceeds the configured limit.");
        result.pages.reserve(pages.size());
        for (std::size_t i=0;i<pages.size();++i) {
            auto &page=pages[i];const auto crop=rectangle(page.getCropBox());
            if (!crop) fail(ErrorCode::malformedPdf,"A PDF page has an invalid crop box.");
            NoteSourcePage info{*crop,rotation(page.getAttribute("/Rotate",false)),1.0};
            const auto unit=page.getObjectHandle().getKey("/UserUnit");
            if (!unit.isNull() && (!unit.getValueAsNumber(info.userUnit) || !std::isfinite(info.userUnit) || info.userUnit<=0))
                fail(ErrorCode::malformedPdf,"A PDF page has an invalid user unit.");
            result.pages.push_back(info);
            auto annotations=page.getAnnotations();
            if (annotations.size()>limits.maximumObjects) fail(ErrorCode::invalidInput,"PDF annotations exceed the configured limit.");
            for (auto annotation:annotations) appendTextNote(result,annotation.getObjectHandle(),i,limits,totalText);
        }
        return result;
    });
}

struct Document::Impl { Bytes bytes; Snapshot state; };
Document::Document(std::unique_ptr<Impl> impl) noexcept:impl_(std::move(impl)){}
Document::Document(Document&&) noexcept=default;
Document& Document::operator=(Document&&) noexcept=default;
Document::~Document()=default;

Result<Document> Document::fromBytes(std::span<const std::byte> bytes) {
    return guarded<Document>([&]{
        auto impl=std::make_unique<Impl>();impl->bytes.assign(bytes.begin(),bytes.end());
        QPDF q;load(q,impl->bytes);impl->state=describe(q);
        return Document(std::move(impl));
    });
}
Bytes Document::toBytes() const {if(!impl_)throw std::logic_error("Moved-from PDF object");return impl_->bytes;}
const std::vector<Page>& Document::pages() const {if(!impl_)throw std::logic_error("Moved-from PDF object");return impl_->state.pages;}
const std::vector<FormField>& Document::formFields() const {if(!impl_)throw std::logic_error("Moved-from PDF object");return impl_->state.fields;}
const std::vector<Attachment>& Document::attachments() const {if(!impl_)throw std::logic_error("Moved-from PDF object");return impl_->state.attachments;}
const std::map<std::string,std::string>& Document::metadata() const {if(!impl_)throw std::logic_error("Moved-from PDF object");return impl_->state.metadata;}
std::string_view Document::version() const {if(!impl_)throw std::logic_error("Moved-from PDF object");return impl_->state.version;}
bool Document::hasDigitalSignatures() const {if(!impl_)throw std::logic_error("Moved-from PDF object");return impl_->state.containsSignatures;}
bool Document::hasXfa() const {if(!impl_)throw std::logic_error("Moved-from PDF object");return impl_->state.hasXfa;}
bool Document::needsAppearances() const {if(!impl_)throw std::logic_error("Moved-from PDF object");return impl_->state.needsAppearances;}
const std::vector<std::string>& Document::warnings() const {if(!impl_)throw std::logic_error("Moved-from PDF object");return impl_->state.warnings;}

Result<Document> Document::extractPages(std::span<const std::size_t> requested) const {
    return guarded<Document>([&]{
        const auto bytes=toBytes();QPDF source;load(source,bytes);mutableInput(source);
        auto pages=QPDFPageDocumentHelper(source).getAllPages();
        const auto chosen=selection(requested,pages.size(),false);
        QPDF destination;destination.emptyPDF();destination.setSuppressWarnings(true);
        for(auto index:chosen)copyPage(destination,source,pages[index]);
        return parsed(serialize(destination,chosen.size(),always));
    });
}
Result<Document> Document::merge(std::span<const PageSelection> selections) {
    return guarded<Document>([&]{
        if(selections.empty())fail(ErrorCode::invalidInput,"At least one document selection is required.");
        QPDF destination;destination.emptyPDF();destination.setSuppressWarnings(true);
        std::vector<Bytes> inputs;std::vector<std::unique_ptr<QPDF>> sources;
        inputs.reserve(selections.size());sources.reserve(selections.size());std::size_t total{};
        for(const auto& item:selections) {
            inputs.push_back(item.document.get().toBytes());auto source=std::make_unique<QPDF>();
            load(*source,inputs.back());mutableInput(*source);
            auto pages=QPDFPageDocumentHelper(*source).getAllPages();
            const auto chosen=selection(item.pages,pages.size(),true);
            if(chosen.size()>std::numeric_limits<std::size_t>::max()-total)fail(ErrorCode::invalidInput,"Page count overflow.");
            for(auto index:chosen)copyPage(destination,*source,pages[index]);
            total+=chosen.size();sources.push_back(std::move(source));
        }
        return parsed(serialize(destination,total,always));
    });
}

Editor::Editor(Document& document) noexcept:document_(document){}
Result<void> Editor::rotatePages(std::span<const std::size_t> requested,int degrees) {
    return guarded<void>([&]{
        if(degrees%90)fail(ErrorCode::invalidInput,"Rotation must be a multiple of 90 degrees.");
        const auto bytes=document_.toBytes();QPDF q;load(q,bytes);mutableInput(q);
        auto pages=QPDFPageDocumentHelper(q).getAllPages();const auto before=describe(q);
        const auto chosen=selection(requested,pages.size(),false);
        if(std::set<std::size_t>(chosen.begin(),chosen.end()).size()!=chosen.size())fail(ErrorCode::invalidInput,"Repeated rotation page indices are not allowed.");
        const int normalized=(degrees%360+360)%360;
        for(auto index:chosen)pages[index].rotatePage(normalized,true);
        auto next=serialize(q,pages.size(),[&](const Snapshot& after){
            for(std::size_t i=0;i<pages.size();++i) {
                const bool selected=std::ranges::find(chosen,i)!=chosen.end();
                if(after.pages[i].clockwiseRotation!=(before.pages[i].clockwiseRotation+(selected?normalized:0))%360)return false;
            }return true;
        });
        document_=parsed(std::move(next));
    });
}
Result<void> Editor::setMetadata(std::span<const MetadataChange> changes) {
    return guarded<void>([&]{
        const std::set<std::string> allowed{"Title","Author","Subject","Keywords","Creator","Producer"};
        if(changes.empty())fail(ErrorCode::invalidInput,"At least one metadata change is required.");
        std::set<std::string> keys;
        for(const auto& change:changes) {
            if(!allowed.contains(change.key)||!keys.insert(change.key).second)fail(ErrorCode::invalidInput,"Metadata keys must be supported and unique.");
            if(change.value)validateUtf8(*change.value);
        }
        const auto bytes=document_.toBytes();QPDF q;load(q,bytes);mutableInput(q);
        auto info=q.getTrailer().getKey("/Info");
        if(!info.isDictionary()){info=q.makeIndirectObject(Object::newDictionary());q.getTrailer().replaceKey("/Info",info);}
        for(const auto& change:changes) {
            if(change.value)info.replaceKey("/"+change.key,Object::newUnicodeString(*change.value));
            else info.removeKey("/"+change.key);
        }
        const auto count=document_.pages().size();
        auto next=serialize(q,count,[&](const Snapshot& after){
            for(const auto& change:changes) {
                const auto found=after.metadata.find(change.key);
                if(change.value?(found==after.metadata.end()||found->second!=*change.value):(found!=after.metadata.end()))return false;
            }return true;
        });document_=parsed(std::move(next));
    });
}
Result<void> Editor::addTextNote(std::size_t page,Box box,std::string_view contents,std::string_view author) {
    return guarded<void>([&]{
        validateBox(box);validateUtf8(contents);validateUtf8(author);
        if(contents.empty())fail(ErrorCode::invalidInput,"A note must have nonempty contents.");
        const auto bytes=document_.toBytes();QPDF q;load(q,bytes);mutableInput(q);
        auto pages=QPDFPageDocumentHelper(q).getAllPages();const std::size_t requested[]{page};selection(requested,pages.size(),false);
        const auto oldCount=document_.pages()[page].annotations.size();
        auto target=pages[page].getObjectHandle();auto note=Object::newDictionary();
        note.replaceKey("/Type",Object::newName("/Annot"));note.replaceKey("/Subtype",Object::newName("/Text"));
        note.replaceKey("/Rect",Object::newArray({Object::newReal(box.x0,12),Object::newReal(box.y0,12),Object::newReal(box.x1,12),Object::newReal(box.y1,12)}));
        note.replaceKey("/Contents",Object::newUnicodeString(std::string(contents)));
        note.replaceKey("/T",Object::newUnicodeString(std::string(author)));
        note.replaceKey("/Name",Object::newName("/Note"));note.replaceKey("/Open",Object::newBool(false));note.replaceKey("/P",target);
        auto annotations=target.getKey("/Annots");
        if(annotations.isNull())annotations=Object::newArray();
        else if(!annotations.isArray())fail(ErrorCode::malformedPdf,"Page Annots must be an array.");
        else annotations=annotations.shallowCopy();
        annotations.appendItem(q.makeIndirectObject(note));target.replaceKey("/Annots",annotations);
        auto next=serialize(q,pages.size(),[&](const Snapshot& after){const auto& notes=after.pages[page].annotations;return notes.size()==oldCount+1&&notes.back().subtype=="/Text"&&notes.back().contents==contents;});
        document_=parsed(std::move(next));
    });
}
Result<void> Editor::setTextField(std::string_view name,std::string_view value) {
    return guarded<void>([&]{
        validateUtf8(name);validateUtf8(value);if(name.empty())fail(ErrorCode::invalidInput,"A field name is required.");
        const auto bytes=document_.toBytes();QPDF q;load(q,bytes);mutableInput(q);
        QPDFAcroFormDocumentHelper forms(q);std::vector<QPDFFormFieldObjectHelper> matches;
        for(auto field:forms.getFormFields())if(field.getFullyQualifiedName()==name)matches.push_back(field);
        if(matches.size()!=1)fail(ErrorCode::invalidInput,"Exactly one existing field must match the name.");
        auto& field=matches.front();if(!field.isText())fail(ErrorCode::unsupportedFeature,"Only existing text fields are supported.");
        const auto flags=static_cast<std::uint32_t>(field.getFlags());
        if(flags&1U)fail(ErrorCode::unsupportedFeature,"Read-only fields cannot be updated.");
        if(flags&(1U<<25U))fail(ErrorCode::unsupportedFeature,"Rich text fields cannot be updated.");
        if(!field.getInheritableFieldValue("/MaxLen").isNull())fail(ErrorCode::unsupportedFeature,"MaxLen-constrained fields are not supported.");
        field.setV(std::string(value),true);field.getObjectHandle().removeKey("/RV");
        for(auto widget:forms.getAnnotationsForField(field))widget.getObjectHandle().removeKey("/AP");
        auto next=serialize(q,document_.pages().size(),[&](const Snapshot& after){const auto found=std::ranges::find_if(after.fields,[&](const FormField& f){return f.name==name;});return found!=after.fields.end()&&found->value==value&&after.needsAppearances;});
        document_=parsed(std::move(next));
    });
}
} // namespace ii::document::pdf
