#include "resources.h"
#include "../components/catalog.h"
#include "../components/verified_file.h"

#include <cwchar>

namespace lite::collection {
namespace {
using components::PackId;
struct RuntimeFile {
    PackId package;
    const wchar_t* path;
    std::uint64_t bytes;
    const char* sha256;
};
#include "ocr_files.inc"
} // namespace

Library::Library(const wchar_t* name,bool korean) {
    const bool regex=std::wcscmp(name,L"libpcre2-16-0.dll")==0;
    const auto engine=regex ? PackId::ocrRegex : PackId::ocrCore;
    const auto recognizer=korean ? PackId::ocrKo : PackId::ocrMain;
    files_.reserve(std::size(runtimeFiles));
    if(!leases_[0].acquire(engine) || (!regex && !leases_[1].acquire(recognizer))) {
        releasePins();return;
    }
    const auto binaryRoot=components::installedRoot(engine);
    const auto modelRoot=regex ? std::filesystem::path{} : components::installedRoot(recognizer);
    if(binaryRoot.empty() || (!regex && modelRoot.empty())) {releasePins();return;}
    for(const auto& asset:runtimeFiles) {
        if(asset.package!=engine && (regex || asset.package!=recognizer))continue;
        const auto& root=asset.package==engine ? binaryRoot : modelRoot;
        const auto pin=components::openVerifiedFile(root/asset.path,asset.bytes,asset.sha256);
        if(pin==INVALID_HANDLE_VALUE){releasePins();return;}
        files_.push_back(pin);
    }
    if(files_.empty())return;
    handle_=LoadLibraryExW((binaryRoot/name).c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!handle_){releasePins();return;}
    directory_=binaryRoot; modelDirectory_=modelRoot;
}
void Library::releasePins() {
    for(auto handle:files_)CloseHandle(handle);
    files_.clear();
    for(auto& lease:leases_)lease.reset();
}
Library::~Library() {
    if(handle_)FreeLibrary(handle_);
    releasePins();
}
} // namespace lite::collection
