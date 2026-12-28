#pragma once
#include "common/xr_layers.h"
#include <commctrl.h>

namespace xrlayers {
struct Review {
    Names suspects,selected,required,manual;
    S previous;
    bool keep=false,reset=false;
    bool pending()const{return reset||!required.empty()||!suspects.empty();}
    template<class Plan> void inspect(Plan& p,const Choices& prefs,const Rows& rows,const S& record){
        auto last=crashed(record);
        for(auto& l:rows){
            if(!l.skip.empty()||prefs.off.count(l.name))continue;
            bool suspect=last.count(l.name)!=0;
            bool bad=known(l.name)&&!prefs.kept.count(l.name);
            if(!suspect&&!bad)continue;
            if(suspect)suspects.insert(l.name);
            if(!l.automatic()){
                manual.insert(l.name);
                p.warn(L"The VR add-on "+xrprobe::W(l.name)+L" can't be switched off for one game alone. If VR keeps crashing, uninstall the program it belongs to:\n   "+l.library);
            }else if(!suspect)required.insert(l.name);
            if(bad&&!l.automatic())p.warn(L"ReShade's VR add-on is installed. It can make Far Cry 2 close as soon as VR starts. Uninstalling ReShade's OpenXR support cures it.");
            if(bad&&l.automatic())p.fix(L"ReShade's VR add-on is on. It makes Far Cry 2 close as soon as VR starts. (It is switched off for this game only. ReShade stays installed.)");
        }
        if(!suspects.empty()){
            previous=record;selected=suspects;
            p.fix(L"Last time, the game closed while these VR add-ons were loading: "+xrprobe::W(join(suspects))+L".");
        }
    }
    void update(Choices& prefs)const{
        if(reset){prefs.off.clear();prefs.kept.clear();return;}
        auto set=[&](const S& n,bool off){
            if(off){prefs.kept.erase(n);prefs.off.insert(n);}
            else {prefs.off.erase(n);prefs.kept.insert(n);}
        };
        if(!keep)for(auto& name:required)set(name,true);
        for(auto& name:suspects)set(name,!keep&&selected.count(name));
    }
};

struct Dialog {
    Review& r;
    W body,fix,cancel;
    HWND list=nullptr;
    static INT_PTR CALLBACK proc(HWND win,UINT msg,WPARAM wp,LPARAM lp){
        auto* d=reinterpret_cast<Dialog*>(GetWindowLongPtrW(win,DWLP_USER));
        if(msg==WM_INITDIALOG){
            d=reinterpret_cast<Dialog*>(lp);
            SetWindowLongPtrW(win,DWLP_USER,lp);
            SetWindowTextW(win,L"Far Cry 2 VR");
            auto add=[&](LPCWSTR cls,LPCWSTR text,DWORD style,int id,int x,int y,int w,int h){
                RECT a{x,y,x+w,y+h};MapDialogRect(win,&a);
                HWND ctrl=CreateWindowExW(0,cls,text,WS_CHILD|WS_VISIBLE|style,a.left,a.top,
                    a.right-a.left,a.bottom-a.top,win,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
                SendMessageW(ctrl,WM_SETFONT,(WPARAM)GetStockObject(DEFAULT_GUI_FONT),TRUE);
                return ctrl;
            };
            add(L"EDIT",d->body.c_str(),ES_MULTILINE|ES_READONLY|WS_VSCROLL|ES_AUTOVSCROLL,201,8,7,314,111);
            auto h=d->list=add(WC_LISTVIEWW,L"",WS_TABSTOP|WS_BORDER|LVS_REPORT|LVS_NOCOLUMNHEADER|LVS_SINGLESEL,202,8,122,314,67);
            ListView_SetExtendedListViewStyle(h,LVS_EX_CHECKBOXES|LVS_EX_FULLROWSELECT);
            RECT rect{};GetClientRect(h,&rect);
            LVCOLUMNW col{};col.mask=LVCF_WIDTH;col.cx=rect.right-GetSystemMetrics(SM_CXVSCROLL);
            SendMessageW(h,LVM_INSERTCOLUMNW,0,(LPARAM)&col);
            int i=0;
            for(auto& name:d->r.suspects){
                W label=xrprobe::W(name)+(d->r.manual.count(name)?L" (can't be switched off here)":L"");
                LVITEMW item{};item.mask=LVIF_TEXT;item.iItem=i;item.pszText=label.data();
                if(SendMessageW(h,LVM_INSERTITEMW,0,(LPARAM)&item)<0){EndDialog(win,IDCANCEL);return TRUE;}
                ListView_SetCheckState(h,i,TRUE);++i;
            }
            HWND go=add(L"BUTTON",d->fix.c_str(),WS_TABSTOP|BS_DEFPUSHBUTTON,101,58,195,100,16);
            add(L"BUTTON",L"Keep them on",WS_TABSTOP,102,163,195,85,16);
            add(L"BUTTON",d->cancel.c_str(),WS_TABSTOP,IDCANCEL,253,195,69,16);
            if(!GetParent(win))SetWindowPos(win,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE);
            SetForegroundWindow(win);SendMessageW(win,DM_SETDEFID,101,0);SetFocus(go);
            return FALSE;
        }
        if(msg==WM_CLOSE){EndDialog(win,IDCANCEL);return TRUE;}
        if(msg!=WM_COMMAND||!d)return FALSE;
        int id=LOWORD(wp);
        if(id==IDCANCEL){EndDialog(win,id);return TRUE;}
        if(id!=101&&id!=102)return FALSE;
        d->r.keep=id==102;
        d->r.selected.clear();
        int i=0;
        for(auto& name:d->r.suspects){
            bool checked=ListView_GetCheckState(d->list,i);++i;
            if(!d->r.keep&&checked){
                if(d->r.manual.count(name)){
                    MessageBoxW(win,L"One ticked add-on can't be switched off here. Remove its tick to go on with it, or uninstall the program it belongs to.",L"Far Cry 2 VR",MB_ICONWARNING);
                    return TRUE;
                }
                d->r.selected.insert(name);
            }
        }
        EndDialog(win,id);return TRUE;
    }
    bool show(HWND parent){
        INITCOMMONCONTROLSEX cc{sizeof cc,ICC_LISTVIEW_CLASSES};InitCommonControlsEx(&cc);
        struct alignas(4) Template{DLGTEMPLATE dlg;WORD menu,cls,title;} t{};
        t.dlg.style=WS_POPUP|WS_CAPTION|WS_SYSMENU|DS_MODALFRAME|DS_CENTER;
        t.dlg.cx=330;t.dlg.cy=219;
        auto result=DialogBoxIndirectParamW(GetModuleHandleW(nullptr),&t.dlg,parent,proc,(LPARAM)this);
        return result==101||result==102;
    }
};
}
