#pragma once

#include <cwchar>
#include "dealer_page.h"

namespace fc2vr::dealer {

struct Legend {
    const wchar_t* nativePickup;
    const wchar_t* navigation;
    const wchar_t* checkout;
    const wchar_t* buy;
};

// Identify the installed Oasis translation by its stock Tutorial/TU10_HEADER.
// An unknown translation keeps the original terminal and all of its labels.
inline constexpr Legend legends[] = {
    {L"PICK UP",L"Left stick \u2195 Browse   \u2194 Category   \u00b7   A Add/remove",
     L"Click left stick to check out   \u00b7   B Back",L"A Buy   \u00b7   X Add/remove   \u00b7   B Back"},
    {L"RAMASSER",L"Stick gauche \u2195 Parcourir   \u2194 Cat\u00e9gorie   \u00b7   A Ajouter/retirer",
     L"Clic stick gauche pour passer en caisse   \u00b7   B Retour",L"A Acheter   \u00b7   X Ajouter/retirer   \u00b7   B Retour"},
    {L"AUFHEBEN",L"Linker Stick \u2195 Liste   \u2194 Kategorie   \u00b7   A Aus-/Abw\u00e4hlen",
     L"Linken Stick dr\u00fccken zur Kasse   \u00b7   B Zur\u00fcck",L"A Kaufen   \u00b7   X Aus-/Abw\u00e4hlen   \u00b7   B Zur\u00fcck"},
    {L"PRENDI",L"Stick sinistro \u2195 Elenco   \u2194 Categoria   \u00b7   A Aggiungi/rimuovi",
     L"Premi lo stick sinistro per la cassa   \u00b7   B Indietro",L"A Acquista   \u00b7   X Aggiungi/rimuovi   \u00b7   B Indietro"},
    {L"RECOGER",L"Stick izquierdo \u2195 Lista   \u2194 Categor\u00eda   \u00b7   A A\u00f1adir/quitar",
     L"Pulsa el stick izquierdo para ir a caja   \u00b7   B Volver",L"A Comprar   \u00b7   X A\u00f1adir/quitar   \u00b7   B Volver"},
    {L"SB\u00cdR\u00c1N\u00cd",L"Lev\u00e1 p\u00e1\u010dka \u2195 Seznam   \u2194 Kategorie   \u00b7   A P\u0159idat/odebrat",
     L"Stisk lev\u00e9 p\u00e1\u010dky p\u0159ejde k pokladn\u011b   \u00b7   B Zp\u011bt",L"A Koupit   \u00b7   X P\u0159idat/odebrat   \u00b7   B Zp\u011bt"},
    {L"FELV\u00c9TEL",L"Bal kar \u2195 Lista   \u2194 Kateg\u00f3ria   \u00b7   A Hozz\u00e1ad/elt\u00e1vol\u00edt",
     L"Nyomd le a bal kart a fizet\u00e9shez   \u00b7   B Vissza",L"A V\u00e1s\u00e1rl\u00e1s   \u00b7   X Hozz\u00e1ad/elt\u00e1vol\u00edt   \u00b7   B Vissza"},
    {L"\u62fe\u3046",L"\u5de6\u30b9\u30c6\u30a3\u30c3\u30af\u3000\u2195 \u5546\u54c1\u3092\u9078\u629e\u3000\u2194 \u30ab\u30c6\u30b4\u30ea\u30fc\u3000\u30fb\u3000A \u8ffd\u52a0\uff0f\u524a\u9664",
     L"\u5de6\u30b9\u30c6\u30a3\u30c3\u30af\u62bc\u3057\u8fbc\u307f\u3067\u30ec\u30b8\u3078\u3000\u30fb\u3000B \u623b\u308b",L"A \u8cfc\u5165\u3000\u30fb\u3000X \u8ffd\u52a0\uff0f\u524a\u9664\u3000\u30fb\u3000B \u623b\u308b"},
    {L"PODNOSZENIE",L"Lewy dr\u0105\u017cek \u2195 Lista   \u2194 Kategoria   \u00b7   A Dodaj/usu\u0144",
     L"Wci\u015bnij lewy dr\u0105\u017cek, aby przej\u015b\u0107 do kasy   \u00b7   B Wstecz",L"A Kup   \u00b7   X Dodaj/usu\u0144   \u00b7   B Wstecz"},
    {L"\u041f\u041e\u0414\u041d\u042f\u0422\u042c",L"\u041b\u0435\u0432\u044b\u0439 \u0441\u0442\u0438\u043a \u2195 \u0421\u043f\u0438\u0441\u043e\u043a   \u2194 \u041a\u0430\u0442\u0435\u0433\u043e\u0440\u0438\u044f   \u00b7   A \u0414\u043e\u0431\u0430\u0432\u0438\u0442\u044c/\u0443\u0431\u0440\u0430\u0442\u044c",
     L"\u041d\u0430\u0436\u043c\u0438 \u043b\u0435\u0432\u044b\u0439 \u0441\u0442\u0438\u043a \u0434\u043b\u044f \u043f\u0435\u0440\u0435\u0445\u043e\u0434\u0430 \u043a \u043e\u043f\u043b\u0430\u0442\u0435   \u00b7   B \u041d\u0430\u0437\u0430\u0434",L"A \u041a\u0443\u043f\u0438\u0442\u044c   \u00b7   X \u0414\u043e\u0431\u0430\u0432\u0438\u0442\u044c/\u0443\u0431\u0440\u0430\u0442\u044c   \u00b7   B \u041d\u0430\u0437\u0430\u0434"},
};

inline const Legend* LegendFor(const wchar_t* nativePickup) {
    if (nativePickup)
        for (const auto& legend : legends)
            if (std::wcscmp(nativePickup,legend.nativePickup)==0) return &legend;
    return nullptr;
}

} // namespace fc2vr::dealer
