#include "components/catalog.h"
#include "components/catalog_internal.h"
#include "components/verified_file.h"
#include "local_files.h"
#include <windows.h>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <thread>

namespace {
using namespace lite::components;
namespace fs=std::filesystem;
void check(bool value,const char* why) { if(!value)throw std::runtime_error(why); }
void verify(const Package& p) {
    check(installed(p.id),"installed marker missing");
    for(const auto& member:description(p.id)->members) {
        const auto path=installedFile(p.id,member.path);
        check(!path.empty(),"published member not visible");
        HANDLE file=openVerifiedFile(path,member.bytes,member.sha256);
        check(file!=INVALID_HANDLE_VALUE,"installed member hash differs");
        CloseHandle(file);
    }
    check(installedFile(p.id,L"../elsewhere.dll").empty(),"external path accepted");
}
void privateChecks(const fs::path& packages,const fs::path& temp) {
    const auto root=temp/L"store";
    check(SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME",root.c_str())!=FALSE,"isolated store unavailable");
    const auto* pkg=package(PackId::vision);
    check(pkg && !installed(pkg->id) && !fs::exists(root),"reading the catalog eagerly created a store");
    auto archive=packages/pkg->asset;
    std::atomic<bool> cancel{true};std::wstring error;
    check(!installLocal(pkg->id,archive,&error,&cancel) && !installed(pkg->id),"cancelled installation became visible");
    const auto corrupt=temp/L"bad.okpkg";
    fs::copy_file(archive,corrupt);
    { std::fstream f(corrupt,std::ios::binary|std::ios::in|std::ios::out);f.put('X'); }
    check(!installLocal(pkg->id,corrupt,&error) && !installed(pkg->id),"tampered archive was published");
    bool first{},second{};
    std::thread a([&]{first=installLocal(pkg->id,archive);}), b([&]{second=installLocal(pkg->id,archive);});
    a.join();b.join();check(first && second,"concurrent install did not converge");verify(*pkg);
    check(!installLocal(pkg->id,corrupt,&error) && installed(pkg->id),"bad retry damaged a good installation");
    const auto path=installedFile(pkg->id,L"okap-vision.dll");
    HANDLE inUse=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    check(inUse!=INVALID_HANDLE_VALUE,"could not pin installed module");
    check(!removeLocal(pkg->id,&error) && installed(pkg->id),"removed a component in use");
    CloseHandle(inUse);
    {
        Lease lease;check(lease.acquire(pkg->id),"cannot acquire the shared activity lease");
        check(!removeLocal(pkg->id,&error) && installed(pkg->id),"removal invalidated an active reader");
    }
    {std::fstream f(path,std::ios::binary|std::ios::in|std::ios::out);f.put('X');}
    if(!installLocal(pkg->id,archive,&error)) {
        std::fprintf(stderr,"Repair failure: %s\n",lite::files::utf8(error).c_str());
        throw std::runtime_error("valid package could not repair a corrupted member");
    }
    verify(*pkg);
    const auto installedDir=installedRoot(pkg->id);
    check(removeLocal(pkg->id,&error) && !installed(pkg->id) && !fs::exists(installedDir),"removal left the package published");
}
void writeAsciiFile(const fs::path& path,std::string_view bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream f(path,std::ios::binary|std::ios::trunc);
    f.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    check(bool(f),"could not write cleanup fixture file");
}
void stageFakeVersion(const fs::path& groupDir,const std::string& sha,bool withMarker=true,bool wrongMarker=false,bool withLease=true) {
    const auto wsha=lite::files::fromUtf8(sha);
    const auto dir=groupDir/wsha;
    fs::create_directories(dir);
    if(withMarker) {
        std::string marker=sha;
        if(wrongMarker)marker[0]=(marker[0]==L'0'?L'1':L'0');
        writeAsciiFile(dir/L".installed",marker);
    }
    writeAsciiFile(dir/L"a.bin","hello");
    writeAsciiFile(dir/L"sub"/L"b.bin","world");
    if(withLease)writeAsciiFile(groupDir/(L".use-"+wsha),"");
}
void cleanupChecks(const fs::path& packages,const fs::path& temp) {
    const auto root=temp/L"cleanup-store";
    check(SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME",root.c_str())!=FALSE,"cleanup store env");
    const auto* vision=package(PackId::vision);
    const auto* runtime=package(PackId::runtime);
    check(vision && runtime,"missing vision/runtime in catalog");
    const std::string oldA(64,'a'), oldB(64,'b'), oldC(64,'c'), oldD(64,'d'), oldE(64,'e'), oldF(64,'f');
    check(oldA!=vision->sha256 && oldB!=runtime->sha256,"synthetic sha collided with catalog");
    const fs::path vGroup=root/fs::path(idName(PackId::vision));
    const fs::path rGroup=root/fs::path(idName(PackId::runtime));

    // 1. Non-existent store is not created.
    cleanupOldVersions();
    check(!fs::exists(root),"cleanupOldVersions created missing store");

    // 2. Post-install deletes stale version dir + .use-<old>.
    stageFakeVersion(vGroup,oldA);
    std::wstring error;
    check(installLocal(PackId::vision,packages/vision->asset,&error),"install vision with stale version");
    verify(*vision);
    check(!fs::exists(vGroup/lite::files::fromUtf8(oldA)) && !fs::exists(vGroup/(L".use-"+lite::files::fromUtf8(oldA))),
          "post-install did not delete stale version");

    // 3. Current version preserved across explicit cleanup.
    cleanupOldVersions();
    verify(*vision);
    check(fs::exists(vGroup/(L".use-"+lite::files::fromUtf8(vision->sha256))),"current lease file removed");

    // 4. Leased old version protected until handle closes.
    stageFakeVersion(vGroup,oldB);
    const auto leaseB=vGroup/(L".use-"+lite::files::fromUtf8(oldB));
    HANDLE heldLease=CreateFileW(leaseB.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    check(heldLease!=INVALID_HANDLE_VALUE,"open held lease");
    cleanupOldVersions(PackId::vision);
    check(fs::exists(vGroup/lite::files::fromUtf8(oldB)) && fs::exists(leaseB),"leased old version deleted");
    CloseHandle(heldLease);
    cleanupOldVersions(PackId::vision);
    check(!fs::exists(vGroup/lite::files::fromUtf8(oldB)) && !fs::exists(leaseB),"released old version survived");

    // 5. Locked member file prevents partial deletion until handle closes.
    stageFakeVersion(vGroup,oldC);
    const auto dirC=vGroup/lite::files::fromUtf8(oldC);
    HANDLE heldMember=CreateFileW((dirC/L"sub"/L"b.bin").c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    check(heldMember!=INVALID_HANDLE_VALUE,"open held member");
    cleanupOldVersions(PackId::vision);
    check(fs::exists(dirC/L".installed") && fs::exists(dirC/L"a.bin") && fs::exists(dirC/L"sub"/L"b.bin") &&
          fs::exists(vGroup/(L".use-"+lite::files::fromUtf8(oldC))),"locked member caused partial deletion");
    CloseHandle(heldMember);
    cleanupOldVersions(PackId::vision);
    check(!fs::exists(dirC) && !fs::exists(vGroup/(L".use-"+lite::files::fromUtf8(oldC))),"unlocked dir survived");

    // 6. Orphan .use-<old> (no dir): locked survives, unlocked deleted.
    const auto orphanLease=vGroup/(L".use-"+lite::files::fromUtf8(oldD));
    writeAsciiFile(orphanLease,"");
    HANDLE heldOrphan=CreateFileW(orphanLease.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    check(heldOrphan!=INVALID_HANDLE_VALUE,"open orphan lease");
    cleanupOldVersions(PackId::vision);
    check(fs::exists(orphanLease),"locked orphan lease deleted");
    CloseHandle(heldOrphan);
    cleanupOldVersions(PackId::vision);
    check(!fs::exists(orphanLease),"unlocked orphan lease survived");

    // 7. Unrelated files/dirs untouched.
    writeAsciiFile(vGroup/L"custom"/L"keep.txt","1");
    stageFakeVersion(vGroup,oldE,false,false,false); // 64-hex without .installed
    stageFakeVersion(vGroup,oldF,true,true,false);   // 64-hex with wrong .installed
    writeAsciiFile(vGroup/L".install-active"/L"tmp","1");
    writeAsciiFile(vGroup/L"notes.txt","1");
    writeAsciiFile(vGroup/L"ok-ap-vision-0123456789abcdef.okpkg","1");
    cleanupOldVersions(PackId::vision);
    check(fs::exists(vGroup/L"custom"/L"keep.txt") && fs::exists(vGroup/lite::files::fromUtf8(oldE)/L"a.bin") &&
          fs::exists(vGroup/lite::files::fromUtf8(oldF)/L".installed") && fs::exists(vGroup/L".install-active"/L"tmp") &&
          fs::exists(vGroup/L"notes.txt") && fs::exists(vGroup/L"ok-ap-vision-0123456789abcdef.okpkg"),
          "unrelated files touched by cleanup");

    // 8. Read-only file untouched until cleared.
    stageFakeVersion(vGroup,oldA);
    const auto roFile=vGroup/lite::files::fromUtf8(oldA)/L"a.bin";
    const DWORD origAttr=GetFileAttributesW(roFile.c_str());
    check(origAttr!=INVALID_FILE_ATTRIBUTES && SetFileAttributesW(roFile.c_str(),origAttr|FILE_ATTRIBUTE_READONLY),
          "set readonly attribute");
    cleanupOldVersions(PackId::vision);
    check(fs::exists(vGroup/lite::files::fromUtf8(oldA)) && fs::exists(roFile),"readonly old version deleted");
    SetFileAttributesW(roFile.c_str(),origAttr);
    cleanupOldVersions(PackId::vision);
    check(!fs::exists(vGroup/lite::files::fromUtf8(oldA)),"cleared readonly old version survived");

    // 9. Portable / offline store untouched when .ok-ap-portable exists.
    stageFakeVersion(vGroup,oldA);
    const auto portableFlag=root/L".ok-ap-portable";
    writeAsciiFile(portableFlag,"");
    cleanupOldVersions();
    check(fs::exists(vGroup/lite::files::fromUtf8(oldA)) && fs::exists(vGroup/(L".use-"+lite::files::fromUtf8(oldA))),
          "portable store was modified by cleanup");
    fs::remove(portableFlag);
    cleanupOldVersions();
    check(!fs::exists(vGroup/lite::files::fromUtf8(oldA)),"non-portable store did not clean after flag removal");

    // 10. Multi-pack startup cleanup even when a pack has no current version installed.
    stageFakeVersion(rGroup,oldB);
    cleanupOldVersions();
    check(!fs::exists(rGroup/lite::files::fromUtf8(oldB)) && !fs::exists(rGroup/(L".use-"+lite::files::fromUtf8(oldB))),
          "stale runtime dir not cleaned when current runtime absent");
    verify(*vision);
}
}
int main(int argc,char** argv) {
    if(argc!=3)return 2;
    const auto temp=fs::temp_directory_path()/(L"OkApPackages-"+lite::files::fromUtf8(lite::files::uniqueId()));
    try {
        check(fs::create_directory(temp),"could not create private test directory");
        check(catalog().size()>=5,"component manifest missing from EXE");
        const auto packages=fs::absolute(argv[1]);
        privateChecks(packages,temp);
        cleanupChecks(packages,temp);
        fs::remove_all(temp);
        const auto suite=fs::absolute(argv[2]);
        check(suite.filename()==L"test-components" && SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME",suite.c_str()),
              "the test suite needs its own component store");
        for(const auto& pkg:catalog()) {
            std::wstring error;
            if(!installLocal(pkg.id,packages/pkg.asset,&error)) { std::fwprintf(stderr,L"%ls: %ls\n",pkg.name.c_str(),error.c_str());return 1; }
            verify(pkg);
        }
        std::puts("Verified offline component install, integrity, cancellation, repair, contention and removal.");
    } catch(const std::exception& e){std::fprintf(stderr,"component test: %s (%lu)\n",e.what(),GetLastError());return 1;}
    return 0;
}
