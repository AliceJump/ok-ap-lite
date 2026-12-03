#pragma once
#include "option_editor.h"
#include "ui_canvas.h"
#include <algorithm>

namespace lite::menu {
// One native EDIT exists only while a row is being edited. Keep IME composition
// messages on its normal Win32 path, including its default input context.
class InlineEdit {
public:
    using Save=bool (*)(int,const std::wstring&,std::wstring&);
    using Feedback=void (*)(const std::wstring&);
    static constexpr int controlId=2198;
    static constexpr int multilineRowDip=96;
    static constexpr UINT lostFocus=WM_APP+0x283;
    HWND window{},row{};
    bool isMultilineRow(HWND target) const { return window && multiline_ && row==target; }
    bool retainsLabel() const { return true; }
    bool composing() const { return composing_; }
    bool start(HWND parent,HWND button,int field,const OptionSpec* definition,const std::wstring& initial,
               bool numeric,bool readOnly,HFONT font,Save save,Feedback feedback,bool multiline=true) {
        if(window && field_==field && row==button){SetFocus(window);return true;}
        if(window && !finish(true,false,false))return false;
        row=button;field_=field;spec_=definition;numeric_=numeric;readOnly_=readOnly;save_=save;feedback_=feedback;
        multiline_=multiline && !numeric;
        original_=initial;shown_=multiline_?optionTextLineEndings(initial,true):initial;
        DWORD style=WS_CHILD|WS_VISIBLE|WS_TABSTOP|(multiline_?0:ES_AUTOHSCROLL)|(readOnly?ES_READONLY:0)|(numeric?ES_RIGHT:0);
        if(multiline_)style|=ES_MULTILINE|ES_WANTRETURN|ES_AUTOVSCROLL;
        window=CreateWindowExW(0,L"EDIT",L"",style,0,0,1,1,parent,reinterpret_cast<HMENU>(INT_PTR(controlId)),GetModuleHandleW(nullptr),nullptr);
        if(!window){row=nullptr;return false;}
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        previous_=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(proc)));
        SendMessageW(window,WM_SETFONT,reinterpret_cast<WPARAM>(font),FALSE);
        SendMessageW(window,EM_SETLIMITTEXT,numeric?64:0x7ffffffd,0);
        SetWindowTextW(window,shown_.c_str());position();SetForegroundWindow(parent);SetFocus(window);
        SendMessageW(window,EM_SETSEL,0,-1);
        return true;
    }
    void position() const {
        if(!window || !row || !IsWindow(row))return;
        auto parent=GetParent(window);RECT bounds{};GetWindowRect(row,&bounds);
        MapWindowPoints(nullptr,parent,reinterpret_cast<POINT*>(&bounds),2);
        int dpi=GetDpiForWindow(parent);auto px=[&](int d){return MulDiv(d,dpi,96);};
        const int rowW=std::max<int>(1,bounds.right-bounds.left);
        if(numeric_){
            wchar_t cur[80]{};GetWindowTextW(window,cur,80);
            auto font=reinterpret_cast<HFONT>(SendMessageW(window,WM_GETFONT,0,0));
            const wchar_t* sample=*cur?cur:shown_.c_str();
            const int width=std::clamp(ui::textWidth(font,sample,true)+px(16),px(42),std::max(px(64),rowW*58/100));
            bounds.left=std::max<LONG>(bounds.left+px(10),bounds.right-width);
            bounds.right-=px(6);bounds.top+=px(3);bounds.bottom-=px(3);
        }
        else if(!multiline_){
            const int width=std::max(px(76),rowW*58/100);
            bounds.left=std::max<LONG>(bounds.left+px(10),bounds.right-width);
            bounds.right-=px(6);bounds.top+=px(3);bounds.bottom-=px(3);
        } else {
            bounds.left+=px(6);bounds.right-=px(6);
            bounds.top+=px(21);bounds.bottom-=px(5);
        }
        SetWindowPos(window,HWND_TOP,bounds.left,bounds.top,std::max<LONG>(1,bounds.right-bounds.left),
                     std::max<LONG>(1,bounds.bottom-bounds.top),SWP_NOACTIVATE);
    }
    bool finish(bool commit,bool cancelInvalid,bool focusRow) {
        if(!window || ending_)return true;
        ending_=true;const auto control=window,originalRow=row;
        bool ok=true;std::wstring failure;
        if(commit && !readOnly_){
            const int n=GetWindowTextLengthW(window);
            std::wstring entered(static_cast<std::size_t>(n)+1,L'\0');const int got=GetWindowTextW(window,entered.data(),n+1);entered.resize(got);
            if(entered!=shown_){
                if(multiline_)entered=optionTextLineEndings(entered,original_.find(L'\r')!=original_.npos);
                ok=save_ && save_(field_,entered,failure);
            }
        }
        if(!ok && !cancelInvalid && window==control){
            ending_=false;feedback_(failure);SetFocus(control);return false;
        }
        if(window==control && IsWindow(control))DestroyWindow(control);
        if(!ok)feedback_(failure);else feedback_({});
        if(focusRow && IsWindow(originalRow))SetFocus(originalRow);
        ending_=false;
        return ok || cancelInvalid;
    }
    bool ownsIme(HWND w) const {
        if(!window||!w)return false;
        wchar_t klass[128]{};
        for(auto top=GetAncestor(w,GA_ROOT);top;top=GetWindow(top,GW_OWNER)){
            GetClassNameW(top,klass,static_cast<int>(std::size(klass)));
            if(!_wcsicmp(klass,L"IME") || !_wcsicmp(klass,L"MSCTFIME UI") ||
               !_wcsnicmp(klass,L"Microsoft.IME.",14) || !_wcsnicmp(klass,L"MSCandUIWindow",14))return true;
        }
        return false;
    }
private:
    int field_{};bool numeric_{},readOnly_{},ending_{},composing_{},multiline_{};
    const OptionSpec* spec_{};std::wstring original_,shown_;WNDPROC previous_{};Save save_{};Feedback feedback_{};
    static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        auto* e=reinterpret_cast<InlineEdit*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(!e)return DefWindowProcW(w,msg,wp,lp);
        auto original=e->previous_;
        if(msg==WM_IME_STARTCOMPOSITION)e->composing_=true;
        if(msg==WM_IME_ENDCOMPOSITION)e->composing_=false;
        if(msg==WM_GETDLGCODE && lp) {
            auto* m=reinterpret_cast<const MSG*>(lp);
            if(m->wParam==VK_RETURN || m->wParam==VK_ESCAPE || (e->numeric_&&(m->wParam==VK_UP||m->wParam==VK_DOWN)))
                return DLGC_WANTMESSAGE;
        }
        if(msg==WM_KEYDOWN && !e->composing_) {
            if(wp==VK_ESCAPE){e->finish(false,true,true);return 0;}
            if(wp==VK_RETURN && (!e->multiline_ || GetKeyState(VK_SHIFT)>=0)){
                e->finish(true,false,true);return 0;
            }
            if(e->numeric_ && e->spec_ && !e->readOnly_ && (wp==VK_UP || wp==VK_DOWN)){
                wchar_t text[80]{};GetWindowTextW(w,text,80);
                const auto& s=*e->spec_;auto n=parseOptionNumber(s,text).value_or(parseOptionNumber(s,e->original_.c_str()).value_or(s.min));
                const auto next=std::clamp<long long>(static_cast<long long>(n)+(wp==VK_UP?s.step:-s.step),s.min,s.max);
                SetWindowTextW(w,optionNumberText(s,static_cast<int>(next)).c_str());SendMessageW(w,EM_SETSEL,0,-1);e->position();return 0;
            }
        }
        if((msg==WM_CHAR || msg==WM_PASTE || msg==WM_CUT) && e->numeric_) {
            const auto res=CallWindowProcW(original,w,msg,wp,lp);
            e->position();
            return res;
        }
        if(msg==WM_KILLFOCUS && !e->ending_ && !e->ownsIme(reinterpret_cast<HWND>(wp)))
            PostMessageW(GetParent(w),lostFocus,reinterpret_cast<WPARAM>(w),0);
        if(msg==WM_NCDESTROY){e->window=nullptr;e->row=nullptr;e->composing_=false;SetWindowLongPtrW(w,GWLP_USERDATA,0);}
        return CallWindowProcW(original,w,msg,wp,lp);
    }
};
} // namespace lite::menu
