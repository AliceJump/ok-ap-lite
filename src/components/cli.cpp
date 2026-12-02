#include "cli.h"
#include "catalog.h"
#include <windows.h>
#include <cwchar>
#include <iterator>

namespace lite::components {
int command(const StartOptions& options) {
    if(catalog().empty()) {writeCommandResult(L"没有可用的组件目录。\r\n",true,options.headless);return 5;}
    if(options.listComponents) {
        std::wstring output;
        for(const auto& p:catalog()) {
            wchar_t size[48]{};
            std::swprintf(size,std::size(size),L"%.2f MiB",p.downloadBytes/1048576.);
            output+=std::wstring(idName(p.id))+L"\t"+p.name+L"\t"+size+L"\t"+(installed(p.id)?L"已安装":L"可安装")+L"\r\n";
        }
        writeCommandResult(output,false,options.headless);return 0;
    }
    const bool all=options.installComponent==L"all";
    const auto* selected=byName(options.installComponent);
    if(!all && !selected) {writeCommandResult(L"本构建没有此组件。\r\n",true,options.headless);return 2;}
    std::filesystem::path folder=options.packageDirectory;
    if(folder.empty()) {
        std::vector<wchar_t> module(32768);
        const auto n=GetModuleFileNameW(nullptr,module.data(),static_cast<DWORD>(module.size()));
        if(n && n<module.size())folder=std::filesystem::path(module.data()).parent_path()/L"components";
    }
    for(const auto& p:catalog()) {
        if(!all && p.id!=selected->id)continue;
        std::error_code ec;std::wstring error;
        const auto file=folder/p.asset;
        bool ok=false;
        if(!folder.empty() && std::filesystem::is_regular_file(file,ec))ok=installLocal(p.id,file,&error);
        else if(options.packageDirectory.empty() && onlineAvailable())ok=installOnline(p.id,&error);
        else error=L"未找到组件文件 "+p.asset;
        if(!ok){writeCommandResult(p.name+L"："+error+L"\r\n",true,options.headless);return 5;}
        writeCommandResult(p.name+L" 已安装。\r\n",false,true);
    }
    return 0;
}
} // namespace lite::components
