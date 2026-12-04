#pragma once
#include "theme.h"
#include <algorithm>
#include <string>

// Reserve the measured height in the scrolling content above the update button.
inline void DrawUpdateSummary(const std::string& note,float scale) {
    const auto pos=ImGui::GetCursorScreenPos();
    const float width=ImGui::GetContentRegionAvail().x;
    const float pad=8*scale;
    ImGui::PushFont(theme::g_fonts.small);
    const float labelWidth=ImGui::CalcTextSize("What's new").x;
    const float inset=labelWidth+3*pad;
    const float wrap=std::max(1.f,width-inset-pad);
    const float lineHeight=ImGui::GetTextLineHeight();
    ImFont* font=ImGui::GetFont();
    const float fontScale=ImGui::GetFontSize()/font->FontSize;
    const char* begin=note.c_str();
    const char* end=begin+note.size();
    const char* second=font->CalcWordWrapPositionA(fontScale,begin,end,wrap);
    while (second<end && *second==' ') ++second;
    std::string visible=note;
    if (second<end && font->CalcWordWrapPositionA(fontScale,second,end,wrap)<end) {
        const float budget=std::max(1.f,wrap-ImGui::CalcTextSize("...").x);
        const char* cut=font->CalcWordWrapPositionA(fontScale,second,end,budget);
        while (cut>second && cut<end && (static_cast<unsigned char>(*cut)&0xc0)==0x80) --cut;
        while (cut>begin && cut[-1]==' ') --cut;
        visible.assign(begin,cut);
        visible+="...";
    }
    const float height=ImGui::CalcTextSize(visible.c_str(),nullptr,false,wrap).y+2*pad;
    auto draw=ImGui::GetWindowDrawList();
    draw->AddRectFilled(pos,{pos.x+width,pos.y+height},IM_COL32(94,68,40,125),3*scale);
    draw->AddRectFilled(pos,{pos.x+2*scale,pos.y+height},theme::Ochre());
    draw->AddText({pos.x+pad,pos.y+pad},theme::Ochre(),"What's new");
    draw->AddText(font,ImGui::GetFontSize(),{pos.x+inset,pos.y+pad},theme::Sand(),visible.c_str(),nullptr,wrap);
    ImGui::Dummy({width,height});
    if (ImGui::IsItemHovered() && visible!=note) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+lineHeight*28);
        ImGui::TextUnformatted(note.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    ImGui::PopFont();
}
