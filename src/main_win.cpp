// Soundboard Multitonic : fenêtre native Win32.
// Joue des sons vers un périphérique audio (ex. un câble virtuel utilisé comme micro).
// Contrôle externe : raccourcis clavier globaux + API HTTP locale (plugin D6).
#include "http.hpp"  // doit venir avant <windows.h> (winsock2)
#include "api.hpp"
#include "mf_decode.hpp"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <objbase.h>
#include <shellapi.h>

#include <cstdlib>
#include <cwchar>

#ifdef _MSC_VER
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

namespace {

enum {
    ID_LIST = 100, ID_ADD, ID_DEL, ID_PLAY, ID_STOPALL,
    ID_G_SEL, ID_G_STOP, ID_G_OUT, ID_G_MON,
    ID_LBL_SND, ID_TRK_SND, ID_PCT_SND, ID_HK_SND, ID_HK_SET, ID_HK_CLR,
    ID_TXT_STOP, ID_HK_STOP, ID_HKS_SET, ID_HKS_CLR,
    ID_CB_OUT, ID_TRK_OUT, ID_PCT_OUT, ID_CB_MON, ID_TRK_MON, ID_PCT_MON, ID_STATUS
};
constexpr UINT_PTR TIMER_REFRESH = 1, TIMER_SHOT = 2;
constexpr int HOTKEY_STOP_ID = 0x7000;

struct Ctl {
    HWND list, add, del, play, stopAll;
    HWND gSel, gStop, gOut, gMon;
    HWND lblSnd, trkSnd, pctSnd, hkSnd, hkSet, hkClr;
    HWND txtStop, hkStop, hksSet, hksClr;
    HWND cbOut, trkOut, pctOut, cbMon, trkMon, pctMon, status;
};

Engine* g_eng = nullptr;
HINSTANCE g_inst = nullptr;
HWND g_wnd = nullptr;
HFONT g_font = nullptr;
Ctl w{};
int g_port = 8765;
std::wstring g_apiErr, g_msg, g_shotPath;
ULONGLONG g_msgUntil = 0;
std::vector<std::string> g_devices, g_rowNames;
std::string g_rowsSig;
bool g_rebuilding = false;
std::map<int, std::string> g_hkMap;

// ---------- utilitaires ----------
std::string w2u(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string o((size_t)n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &o[0], n, nullptr, nullptr);
    return o;
}
std::wstring u2w(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring o((size_t)n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &o[0], n);
    return o;
}
std::wstring lowerW(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

std::wstring hkText(const Hotkey& h) {
    if (!h.valid()) return L"";
    std::wstring s;
    if (h.mods & MOD_CONTROL) s += L"Ctrl+";
    if (h.mods & MOD_ALT) s += L"Alt+";
    if (h.mods & MOD_SHIFT) s += L"Maj+";
    if (h.mods & MOD_WIN) s += L"Win+";
    LONG lp = (LONG)(MapVirtualKeyW(h.vk, MAPVK_VK_TO_VSC) << 16);
    switch (h.vk) {
        case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
        case VK_LEFT: case VK_UP: case VK_RIGHT: case VK_DOWN: case VK_DIVIDE: case VK_NUMLOCK:
            lp |= (1 << 24);
    }
    wchar_t n[64] = {};
    if (GetKeyNameTextW(lp, n, 64) <= 0) swprintf(n, 64, L"#%u", h.vk);
    return s + n;
}
Hotkey fromCtl(HWND hk) {
    LRESULT r = SendMessageW(hk, HKM_GETHOTKEY, 0, 0);
    BYTE vk = LOBYTE(r), f = HIBYTE(r);
    Hotkey h;
    h.vk = vk;
    h.mods = ((f & HOTKEYF_SHIFT) ? MOD_SHIFT : 0) | ((f & HOTKEYF_CONTROL) ? MOD_CONTROL : 0) | ((f & HOTKEYF_ALT) ? MOD_ALT : 0);
    return h;
}
void toCtl(HWND hk, const Hotkey& h) {
    BYTE f = 0;
    if (h.mods & MOD_SHIFT) f |= HOTKEYF_SHIFT;
    if (h.mods & MOD_CONTROL) f |= HOTKEYF_CONTROL;
    if (h.mods & MOD_ALT) f |= HOTKEYF_ALT;
    SendMessageW(hk, HKM_SETHOTKEY, MAKEWORD((BYTE)h.vk, f), 0);
}

void setMsg(const std::wstring& m) {
    g_msg = m;
    g_msgUntil = GetTickCount64() + 7000;
}

std::string selectedName() {
    int i = ListView_GetNextItem(w.list, -1, LVNI_SELECTED);
    return (i >= 0 && i < (int)g_rowNames.size()) ? g_rowNames[(size_t)i] : std::string();
}

void setPct(HWND lbl, int v) {
    wchar_t b[16];
    swprintf(b, 16, L"%d %%", v);
    SetWindowTextW(lbl, b);
}

// ---------- liste ----------
void updateSelPanel() {
    std::string name = selectedName();
    SoundInfo info;
    bool found = false;
    if (!name.empty())
        for (auto& s : g_eng->list()) if (s.name == name) { info = s; found = true; break; }
    for (HWND h : {w.trkSnd, w.hkSnd, w.hkSet, w.hkClr, w.del, w.play}) EnableWindow(h, found);
    if (found) {
        SetWindowTextW(w.lblSnd, (L"« " + u2w(info.name) + L" »").c_str());
        int pct = (int)std::lround(info.volume * 100);
        SendMessageW(w.trkSnd, TBM_SETPOS, TRUE, pct);
        setPct(w.pctSnd, pct);
        toCtl(w.hkSnd, info.hk);
    } else {
        SetWindowTextW(w.lblSnd, L"Sélectionne un son dans la liste.");
        SendMessageW(w.trkSnd, TBM_SETPOS, TRUE, 100);
        setPct(w.pctSnd, 100);
        toCtl(w.hkSnd, Hotkey());
    }
}

void setCellIfChanged(int row, int col, const std::wstring& text) {
    wchar_t cur[64] = {};
    ListView_GetItemText(w.list, row, col, cur, 64);
    if (text != cur) { ListView_SetItemText(w.list, row, col, (LPWSTR)text.c_str()); }
}

void refreshList(bool force) {
    auto items = g_eng->list();
    std::string sig;
    for (auto& s : items)
        sig += s.name + "|" + std::to_string((int)std::lround(s.seconds * 10)) + "|" + std::to_string(s.hk.mods) + "," + std::to_string(s.hk.vk) + "\n";
    bool rebuilt = false;
    if (force || sig != g_rowsSig) {
        std::string keep = selectedName();
        g_rowsSig = sig;
        g_rebuilding = true;
        ListView_DeleteAllItems(w.list);
        g_rowNames.clear();
        int i = 0, selIdx = -1;
        for (auto& s : items) {
            std::wstring n = u2w(s.name);
            LVITEMW it{};
            it.mask = LVIF_TEXT;
            it.iItem = i;
            it.pszText = (LPWSTR)n.c_str();
            ListView_InsertItem(w.list, &it);
            wchar_t d[32];
            swprintf(d, 32, L"%.1f s", s.seconds);
            std::wstring dur = d, hk = hkText(s.hk);
            ListView_SetItemText(w.list, i, 1, (LPWSTR)dur.c_str());
            ListView_SetItemText(w.list, i, 3, (LPWSTR)hk.c_str());
            g_rowNames.push_back(s.name);
            if (s.name == keep) selIdx = i;
            ++i;
        }
        if (selIdx >= 0) ListView_SetItemState(w.list, selIdx, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        g_rebuilding = false;
        rebuilt = true;
    }
    for (size_t i = 0; i < items.size() && i < g_rowNames.size(); ++i) {
        wchar_t v[16];
        swprintf(v, 16, L"%d %%", (int)std::lround(items[i].volume * 100));
        setCellIfChanged((int)i, 2, v);
        setCellIfChanged((int)i, 4, items[i].playing ? L"Lecture" : L"");
    }
    if (rebuilt) updateSelPanel();
}

// ---------- raccourcis globaux ----------
void registerHotkeys() {
    for (auto& kv : g_hkMap) UnregisterHotKey(g_wnd, kv.first);
    g_hkMap.clear();
    UnregisterHotKey(g_wnd, HOTKEY_STOP_ID);
    std::wstring failed;
    int id = 1;
    for (auto& s : g_eng->list()) {
        if (!s.hk.valid()) continue;
        if (RegisterHotKey(g_wnd, id, s.hk.mods | MOD_NOREPEAT, s.hk.vk)) g_hkMap[id++] = s.name;
        else failed += (failed.empty() ? L"" : L", ") + u2w(s.name) + L" (" + hkText(s.hk) + L")";
    }
    Hotkey st = g_eng->settings().stopHk;
    if (st.valid() && !RegisterHotKey(g_wnd, HOTKEY_STOP_ID, st.mods | MOD_NOREPEAT, st.vk))
        failed += (failed.empty() ? L"" : L", ") + std::wstring(L"Tout arrêter (") + hkText(st) + L")";
    if (!failed.empty()) setMsg(L"Raccourci indisponible (déjà utilisé par un autre programme) : " + failed);
}

// ---------- périphériques ----------
void fillCombo(HWND cb, const wchar_t* first, const std::string& current) {
    SendMessageW(cb, CB_RESETCONTENT, 0, 0);
    SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)first);
    for (auto& d : g_devices) SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)u2w(d).c_str());
    int sel = 0;
    if (!current.empty()) {
        sel = -1;
        for (size_t i = 0; i < g_devices.size(); ++i) if (g_devices[i] == current) sel = (int)i + 1;
        if (sel < 0) {
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)(u2w(current) + L" (introuvable)").c_str());
            sel = (int)g_devices.size() + 1;
        }
    }
    SendMessageW(cb, CB_SETCURSEL, (WPARAM)sel, 0);
}
// -1 = entrée « introuvable » (inchangée)
bool deviceFromCombo(HWND cb, std::string& out) {
    int i = (int)SendMessageW(cb, CB_GETCURSEL, 0, 0);
    if (i == 0) { out.clear(); return true; }
    if (i >= 1 && i <= (int)g_devices.size()) { out = g_devices[(size_t)i - 1]; return true; }
    return false;
}

void updateStatus() {
    std::wstring s;
    if (GetTickCount64() < g_msgUntil && !g_msg.empty()) s = g_msg;
    else {
        auto st = g_eng->settings();
        if (!g_apiErr.empty()) s = L"Plugin D6 inactif : " + g_apiErr;
        else if (!st.outRunning && !st.outErr.empty()) s = L"Sortie micro : " + u2w(st.outErr);
        else if (!st.monDev.empty() && !st.monRunning && !st.monErr.empty()) s = L"Retour casque : " + u2w(st.monErr);
        else s = L"Prêt. Double-clique un son pour le jouer.  Données : " + u2w(g_eng->dataDir());
    }
    wchar_t cur[512] = {};
    GetWindowTextW(w.status, cur, 512);
    if (s != cur) SetWindowTextW(w.status, s.c_str());
}

// ---------- ajout / suppression ----------
void addFiles(const std::vector<std::wstring>& paths) {
    HCURSOR old = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    std::wstring errors;
    int added = 0;
    for (auto& p : paths) {
        fs::path fp(p);
        std::error_code ec;
        if (fs::is_directory(fp, ec)) continue;
        std::vector<int16_t> pcm;
        std::string err;
        bool ok = false;
        if (lowerW(fp.extension().wstring()) == L".wav") {
            std::ifstream f(fp, std::ios::binary);
            if (f) {
                std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                ok = decodeWav(b, pcm, err);
            }
        }
        if (!ok) {
            std::string e2;
            ok = decodeWithMediaFoundation(p, pcm, e2);
            if (!ok && !e2.empty()) err = e2;
        }
        if (ok) {
            std::string fin, e3;
            ok = g_eng->addPcm(fp.stem().u8string(), std::move(pcm), fin, e3);
            if (ok) ++added; else err = e3;
        }
        if (!ok) errors += L"\n• " + fp.filename().wstring() + L" : " + u2w(err);
    }
    SetCursor(old);
    refreshList(true);
    if (!errors.empty()) MessageBoxW(g_wnd, (L"Certains fichiers n'ont pas pu être ajoutés :" + errors).c_str(), L"Soundboard", MB_ICONWARNING);
    else if (added) setMsg(std::to_wstring(added) + (added > 1 ? L" sons ajoutés." : L" son ajouté."));
}

void pickAndAdd() {
    std::vector<wchar_t> buf(65536, 0);
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = g_wnd;
    o.lpstrFilter = L"Fichiers audio\0*.wav;*.mp3;*.m4a;*.aac;*.flac;*.wma\0Tous les fichiers\0*.*\0";
    o.lpstrFile = buf.data();
    o.nMaxFile = (DWORD)buf.size();
    o.lpstrTitle = L"Ajouter des sons";
    o.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return;
    std::vector<std::wstring> paths;
    std::wstring first = buf.data();
    const wchar_t* next = buf.data() + first.size() + 1;
    if (*next == 0) paths.push_back(first);
    else
        while (*next) {
            std::wstring f = next;
            paths.push_back(first + L"\\" + f);
            next += f.size() + 1;
        }
    addFiles(paths);
}

void deleteSelected() {
    std::string n = selectedName();
    if (n.empty()) return;
    if (MessageBoxW(g_wnd, (L"Supprimer « " + u2w(n) + L" » ?").c_str(), L"Soundboard", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    g_eng->removeSound(n);
    refreshList(true);
    registerHotkeys();
}
void playSelected() {
    std::string n = selectedName();
    if (!n.empty()) g_eng->play(n, "restart");
}

bool hotkeyOk(const Hotkey& h) {
    if (!h.valid()) { MessageBoxW(g_wnd, L"Choisis d'abord une combinaison : clique dans la case puis appuie sur les touches.", L"Soundboard", MB_ICONINFORMATION); return false; }
    return true;
}

// ---------- mise en page ----------
void layout(int W, int H) {
    const int M = 12, G = 12, rowH = 30, statusH = 20, outH = 100, selH = 108;
    auto mv = [](HWND h, int x, int y, int cx, int cy) { MoveWindow(h, x, y, cx, cy, TRUE); };
    mv(w.add, M, M, 180, rowH);
    mv(w.del, M + 188, M, 110, rowH);
    mv(w.play, M + 306, M, 110, rowH);
    mv(w.stopAll, W - M - 140, M, 140, rowH);
    int statusY = H - M - statusH, outY = statusY - 8 - outH, selY = outY - 8 - selH, listY = M + rowH + 8;
    int listH = std::max(80, selY - 8 - listY);
    mv(w.list, M, listY, W - 2 * M, listH);
    int nameW = std::max(120, W - 2 * M - 24 - (80 + 80 + 170 + 90));
    ListView_SetColumnWidth(w.list, 0, nameW);

    int colW = (W - 2 * M - G) / 2, lx = M, rx = M + colW + G;
    const int btnW = 80, hkW = colW - 24 - 2 * (btnW + 6);
    // Son sélectionné
    mv(w.gSel, lx, selY, colW, selH);
    mv(w.lblSnd, lx + 12, selY + 22, colW - 24, 18);
    mv(w.trkSnd, lx + 8, selY + 44, colW - 16 - 52, 28);
    mv(w.pctSnd, lx + colW - 8 - 48, selY + 50, 48, 18);
    mv(w.hkSnd, lx + 12, selY + 76, hkW, 24);
    mv(w.hkSet, lx + 12 + hkW + 6, selY + 75, btnW, 26);
    mv(w.hkClr, lx + 12 + hkW + 12 + btnW, selY + 75, btnW, 26);
    // Raccourci « Tout arrêter »
    mv(w.gStop, rx, selY, colW, selH);
    mv(w.txtStop, rx + 12, selY + 22, colW - 24, 46);
    mv(w.hkStop, rx + 12, selY + 76, hkW, 24);
    mv(w.hksSet, rx + 12 + hkW + 6, selY + 75, btnW, 26);
    mv(w.hksClr, rx + 12 + hkW + 12 + btnW, selY + 75, btnW, 26);
    // Sorties
    mv(w.gOut, lx, outY, colW, outH);
    mv(w.cbOut, lx + 12, outY + 24, colW - 24, 240);
    mv(w.trkOut, lx + 8, outY + 58, colW - 16 - 52, 28);
    mv(w.pctOut, lx + colW - 8 - 48, outY + 64, 48, 18);
    mv(w.gMon, rx, outY, colW, outH);
    mv(w.cbMon, rx + 12, outY + 24, colW - 24, 240);
    mv(w.trkMon, rx + 8, outY + 58, colW - 16 - 52, 28);
    mv(w.pctMon, rx + colW - 8 - 48, outY + 64, 48, 18);
    mv(w.status, M, statusY, W - 2 * M, statusH);
}

HWND mk(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex = 0) {
    return CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, g_wnd, (HMENU)(INT_PTR)id, g_inst, nullptr);
}
BOOL CALLBACK setFontCb(HWND h, LPARAM f) {
    SendMessageW(h, WM_SETFONT, (WPARAM)f, TRUE);
    return TRUE;
}

void initTrackbar(HWND t) {
    SendMessageW(t, TBM_SETRANGE, TRUE, MAKELONG(0, 150));
    SendMessageW(t, TBM_SETPAGESIZE, 0, 10);
    SendMessageW(t, TBM_SETPOS, TRUE, 100);
}

void createControls() {
    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof ncm;
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);

    w.gSel = mk(L"BUTTON", L"Son sélectionné", BS_GROUPBOX, ID_G_SEL);
    w.gStop = mk(L"BUTTON", L"Raccourci « Tout arrêter »", BS_GROUPBOX, ID_G_STOP);
    w.gOut = mk(L"BUTTON", L"Sortie vers le micro (ex. CABLE Input)", BS_GROUPBOX, ID_G_OUT);
    w.gMon = mk(L"BUTTON", L"Retour casque (pour t'entendre)", BS_GROUPBOX, ID_G_MON);

    w.add = mk(L"BUTTON", L"Ajouter des sons…", BS_PUSHBUTTON | WS_TABSTOP, ID_ADD);
    w.del = mk(L"BUTTON", L"Supprimer", BS_PUSHBUTTON | WS_TABSTOP, ID_DEL);
    w.play = mk(L"BUTTON", L"Jouer", BS_PUSHBUTTON | WS_TABSTOP, ID_PLAY);
    w.stopAll = mk(L"BUTTON", L"Tout arrêter", BS_PUSHBUTTON | WS_TABSTOP, ID_STOPALL);
    w.list = mk(WC_LISTVIEW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP, ID_LIST, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(w.list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
    const wchar_t* heads[] = {L"Nom", L"Durée", L"Volume", L"Raccourci", L"État"};
    const int widths[] = {300, 80, 80, 170, 90};
    for (int i = 0; i < 5; ++i) {
        LVCOLUMNW c{};
        c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        c.pszText = (LPWSTR)heads[i];
        c.cx = widths[i];
        c.iSubItem = i;
        ListView_InsertColumn(w.list, i, &c);
    }

    w.lblSnd = mk(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, ID_LBL_SND);
    w.trkSnd = mk(TRACKBAR_CLASS, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, ID_TRK_SND);
    w.pctSnd = mk(L"STATIC", L"100 %", SS_RIGHT, ID_PCT_SND);
    w.hkSnd = mk(HOTKEY_CLASS, L"", WS_TABSTOP, ID_HK_SND, WS_EX_CLIENTEDGE);
    w.hkSet = mk(L"BUTTON", L"Définir", BS_PUSHBUTTON | WS_TABSTOP, ID_HK_SET);
    w.hkClr = mk(L"BUTTON", L"Effacer", BS_PUSHBUTTON | WS_TABSTOP, ID_HK_CLR);

    w.txtStop = mk(L"STATIC", L"Coupe tous les sons depuis n'importe quel programme (par exemple une touche STOP du D6).", SS_LEFT, ID_TXT_STOP);
    w.hkStop = mk(HOTKEY_CLASS, L"", WS_TABSTOP, ID_HK_STOP, WS_EX_CLIENTEDGE);
    w.hksSet = mk(L"BUTTON", L"Définir", BS_PUSHBUTTON | WS_TABSTOP, ID_HKS_SET);
    w.hksClr = mk(L"BUTTON", L"Effacer", BS_PUSHBUTTON | WS_TABSTOP, ID_HKS_CLR);
    for (HWND h : {w.hkSnd, w.hkStop})  // une touche seule ou Maj seul devient Ctrl+Alt+touche
        SendMessageW(h, HKM_SETRULES, HKCOMB_NONE | HKCOMB_S, MAKELPARAM(HOTKEYF_CONTROL | HOTKEYF_ALT, 0));

    w.cbOut = mk(WC_COMBOBOX, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_CB_OUT);
    w.trkOut = mk(TRACKBAR_CLASS, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, ID_TRK_OUT);
    w.pctOut = mk(L"STATIC", L"100 %", SS_RIGHT, ID_PCT_OUT);
    w.cbMon = mk(WC_COMBOBOX, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_CB_MON);
    w.trkMon = mk(TRACKBAR_CLASS, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, ID_TRK_MON);
    w.pctMon = mk(L"STATIC", L"100 %", SS_RIGHT, ID_PCT_MON);
    w.status = mk(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, ID_STATUS);
    for (HWND t : {w.trkSnd, w.trkOut, w.trkMon}) initTrackbar(t);

    EnumChildWindows(g_wnd, setFontCb, (LPARAM)g_font);

    // valeurs initiales
    g_devices = listAudioDevices();
    auto st = g_eng->settings();
    fillCombo(w.cbOut, L"(Périphérique par défaut)", st.outDev);
    fillCombo(w.cbMon, L"(Désactivé)", st.monDev);
    int po = (int)std::lround(st.outVol * 100), pm = (int)std::lround(st.monVol * 100);
    SendMessageW(w.trkOut, TBM_SETPOS, TRUE, po);
    SendMessageW(w.trkMon, TBM_SETPOS, TRUE, pm);
    setPct(w.pctOut, po);
    setPct(w.pctMon, pm);
    toCtl(w.hkStop, st.stopHk);
}

void saveShot(const std::wstring& path) {
    RECT r;
    GetClientRect(g_wnd, &r);
    int W = r.right, H = r.bottom;
    HDC wdc = GetDC(g_wnd);
    HDC mdc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, W, H);
    HGDIOBJ old = SelectObject(mdc, bmp);
    PrintWindow(g_wnd, mdc, 3 /* PW_CLIENTONLY | PW_RENDERFULLCONTENT */);
    BITMAPINFOHEADER bi{};
    bi.biSize = sizeof bi; bi.biWidth = W; bi.biHeight = H; bi.biPlanes = 1; bi.biBitCount = 24; bi.biCompression = BI_RGB;
    int stride = ((W * 3 + 3) / 4) * 4;
    std::vector<BYTE> px((size_t)stride * (size_t)H);
    GetDIBits(mdc, bmp, 0, (UINT)H, px.data(), (BITMAPINFO*)&bi, DIB_RGB_COLORS);
    BITMAPFILEHEADER fh{};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof fh + sizeof bi;
    fh.bfSize = fh.bfOffBits + (DWORD)px.size();
    std::ofstream f(fs::path(path), std::ios::binary);
    f.write((const char*)&fh, sizeof fh);
    f.write((const char*)&bi, sizeof bi);
    f.write((const char*)px.data(), (std::streamsize)px.size());
    SelectObject(mdc, old);
    DeleteObject(bmp);
    DeleteDC(mdc);
    ReleaseDC(g_wnd, wdc);
}

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE:
            g_wnd = h;
            return 0;
        case WM_SIZE:
            if (w.list) layout(LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_GETMINMAXINFO: {
            auto* m = (MINMAXINFO*)lp;
            m->ptMinTrackSize.x = 780;
            m->ptMinTrackSize.y = 540;
            return 0;
        }
        case WM_TIMER:
            if (wp == TIMER_REFRESH) { refreshList(false); updateStatus(); }
            else if (wp == TIMER_SHOT) {
                KillTimer(h, TIMER_SHOT);
                saveShot(g_shotPath);
                DestroyWindow(h);
            }
            return 0;
        case WM_HOTKEY: {
            if ((int)wp == HOTKEY_STOP_ID) g_eng->stop("");
            else {
                auto it = g_hkMap.find((int)wp);
                if (it != g_hkMap.end()) g_eng->play(it->second, "restart");
            }
            return 0;
        }
        case WM_DROPFILES: {
            HDROP d = (HDROP)wp;
            UINT n = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0);
            std::vector<std::wstring> paths;
            for (UINT i = 0; i < n; ++i) {
                UINT len = DragQueryFileW(d, i, nullptr, 0);
                std::wstring s(len, L'\0');
                DragQueryFileW(d, i, &s[0], len + 1);
                paths.push_back(s);
            }
            DragFinish(d);
            addFiles(paths);
            return 0;
        }
        case WM_NOTIFY: {
            auto* nh = (NMHDR*)lp;
            if (nh->idFrom != ID_LIST) break;
            if (nh->code == NM_DBLCLK) playSelected();
            else if (nh->code == LVN_ITEMCHANGED) { if (!g_rebuilding) updateSelPanel(); }
            else if (nh->code == LVN_KEYDOWN) {
                WORD k = ((NMLVKEYDOWN*)lp)->wVKey;
                if (k == VK_DELETE) deleteSelected();
                else if (k == VK_RETURN) playSelected();
            }
            return 0;
        }
        case WM_HSCROLL: {
            HWND src = (HWND)lp;
            int pos = (int)SendMessageW(src, TBM_GETPOS, 0, 0);
            bool save = LOWORD(wp) == TB_ENDTRACK;
            if (src == w.trkSnd) {
                std::string n = selectedName();
                if (!n.empty()) g_eng->setSoundVolume(n, pos / 100.f, save);
                setPct(w.pctSnd, pos);
            } else if (src == w.trkOut) {
                g_eng->setOutVolume(pos / 100.f, save);
                setPct(w.pctOut, pos);
            } else if (src == w.trkMon) {
                g_eng->setMonVolume(pos / 100.f, save);
                setPct(w.pctMon, pos);
            }
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp), code = HIWORD(wp);
            switch (id) {
                case ID_ADD: pickAndAdd(); break;
                case ID_DEL: deleteSelected(); break;
                case ID_PLAY: playSelected(); break;
                case ID_STOPALL: g_eng->stop(""); break;
                case ID_HK_SET: {
                    std::string n = selectedName();
                    Hotkey k = fromCtl(w.hkSnd);
                    if (n.empty() || !hotkeyOk(k)) break;
                    g_eng->setHotkey(n, k);
                    refreshList(true);
                    registerHotkeys();
                    break;
                }
                case ID_HK_CLR: {
                    std::string n = selectedName();
                    if (n.empty()) break;
                    g_eng->setHotkey(n, Hotkey());
                    toCtl(w.hkSnd, Hotkey());
                    refreshList(true);
                    registerHotkeys();
                    break;
                }
                case ID_HKS_SET: {
                    Hotkey k = fromCtl(w.hkStop);
                    if (!hotkeyOk(k)) break;
                    g_eng->setStopHotkey(k);
                    registerHotkeys();
                    break;
                }
                case ID_HKS_CLR:
                    g_eng->setStopHotkey(Hotkey());
                    toCtl(w.hkStop, Hotkey());
                    registerHotkeys();
                    break;
                case ID_CB_OUT:
                case ID_CB_MON:
                    if (code == CBN_SELCHANGE) {
                        std::string dev;
                        HWND cb = id == ID_CB_OUT ? w.cbOut : w.cbMon;
                        if (deviceFromCombo(cb, dev)) {
                            if (id == ID_CB_OUT) g_eng->setOutput(dev); else g_eng->setMonitor(dev);
                        }
                        updateStatus();
                    }
                    break;
            }
            return 0;
        }
        case WM_CLOSE:
            DestroyWindow(h);
            return 0;
        case WM_DESTROY:
            KillTimer(h, TIMER_REFRESH);
            for (auto& kv : g_hkMap) UnregisterHotKey(h, kv.first);
            UnregisterHotKey(h, HOTKEY_STOP_ID);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

int WINAPI WinMain(HINSTANCE hi, HINSTANCE, LPSTR, int show) {
    g_inst = hi;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    fs::path data;
    {
        const wchar_t* ad = _wgetenv(L"APPDATA");
        data = (ad ? fs::path(ad) : fs::current_path()) / L"Soundboard";
    }
    std::wstring decIn, decOut;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--port" && i + 1 < argc) g_port = _wtoi(argv[++i]);
        else if (a == L"--data" && i + 1 < argc) data = argv[++i];
        else if (a == L"--shot" && i + 1 < argc) g_shotPath = argv[++i];
        else if (a == L"--decode-test" && i + 2 < argc) { decIn = argv[i + 1]; decOut = argv[i + 2]; i += 2; }
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    if (!decIn.empty()) {  // mode test : décode un fichier et écrit le résultat dans un fichier texte
        std::vector<int16_t> pcm;
        std::string err, line;
        bool ok = false;
        if (lowerW(fs::path(decIn).extension().wstring()) == L".wav") {
            std::ifstream f(fs::path(decIn), std::ios::binary);
            std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            ok = decodeWav(b, pcm, err);
        }
        if (!ok) ok = decodeWithMediaFoundation(decIn, pcm, err);
        if (ok) line = "OK " + std::to_string(pcm.size() / 2.0 / kRate) + " s";
        else line = "ECHEC " + err;
        std::ofstream(fs::path(decOut)) << line << "\n";
        return ok ? 0 : 1;
    }

    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_HOTKEY_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    HANDLE mtx = CreateMutexW(nullptr, TRUE, (L"Local\\MultitonicSoundboard_" + std::to_wstring(g_port)).c_str());
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr, L"Soundboard est déjà lancé.", L"Soundboard", MB_ICONINFORMATION);
        return 0;
    }

    std::error_code ec;
    fs::create_directories(data, ec);
    Engine eng(data);
    g_eng = &eng;
    eng.init();

    HttpServer srv;
    std::string err;
    if (!srv.start(g_port, [&](const Request& rq) { return handleApi(eng, rq, g_port); }, err)) g_apiErr = u2w(err);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"MultitonicSoundboard";
    RegisterClassExW(&wc);
    HWND wnd = CreateWindowExW(WS_EX_ACCEPTFILES, wc.lpszClassName, L"Soundboard", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 900, 680,
                               nullptr, nullptr, hi, nullptr);
    g_wnd = wnd;
    createControls();
    RECT rc;
    GetClientRect(wnd, &rc);
    layout(rc.right, rc.bottom);
    refreshList(true);
    registerHotkeys();
    updateStatus();
    SetTimer(wnd, TIMER_REFRESH, 300, nullptr);
    if (!g_shotPath.empty()) SetTimer(wnd, TIMER_SHOT, 2500, nullptr);
    ShowWindow(wnd, show);
    UpdateWindow(wnd);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    srv.stop();
    eng.shutdown();
    if (mtx) CloseHandle(mtx);
    return 0;
}
