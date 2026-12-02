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
}
int main(int argc,char** argv) {
    if(argc!=3)return 2;
    const auto temp=fs::temp_directory_path()/(L"OkApPackages-"+lite::files::fromUtf8(lite::files::uniqueId()));
    try {
        check(fs::create_directory(temp),"could not create private test directory");
        check(catalog().size()>=5,"component manifest missing from EXE");
        const auto packages=fs::absolute(argv[1]);
        privateChecks(packages,temp);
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
