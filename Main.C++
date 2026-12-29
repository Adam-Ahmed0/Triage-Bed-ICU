#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#define NOMINMAX
#ifndef ER_LOGIC_ONLY
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#endif
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <map>
#include <queue>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>
#ifndef ER_LOGIC_ONLY
#include <windows.h>      // must come BEFORE "using namespace std" (avoids 'byte' ambiguity)
#include <commctrl.h>
#ifdef _MSC_VER
#pragma comment(lib, "comctl32.lib")
#pragma comment(linker, "/SUBSYSTEM:WINDOWS")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif
#ifndef EM_SETCUEBANNER
#define EM_SETCUEBANNER 0x1501
#endif
#ifndef LVS_EX_DOUBLEBUFFER
#define LVS_EX_DOUBLEBUFFER 0x00010000
#endif
#endif
using namespace std;
// ======================================================================
// 1) CONSTANTS + TRIAGE CLASSIFICATION + DOCTOR ROUTING
// ======================================================================
static const char* APP_TITLE = "BMSE MEDICAL CENTER - ER TRIAGE & BED ALLOCATION SYSTEM";
// Header: Quran verse (written with \u escapes so every compiler reads it correctly) + team names
static const wchar_t* HDR_VERSE = L"                                        \uFD3F \u0648\u064E\u0625\u0650\u0630\u064E\u0627 \u0645\u064E\u0631\u0650\u0636\u0652\u062A\u064F \u0641\u064E\u0647\u064F\u0648\u064E \u064A\u064E\u0634\u0652\u0641\u0650\u064A\u0646\u0650 \uFD3E";
static const wchar_t* HDR_TEAM = L"Abdelrahman Amr Shawky   |   Adam Ahmed Reda  |  AlHussein Mohamed Hassan   |   "
L"Ibrahim Mohamed Gaber   |   Ahmed Ehab Fathy   |   Abanoub  Khalil";
enum Bed { ICU = 0, WARD = 1, OBS = 2 };
static const char* BED_NAMES[3] = { "ICU", "Ward", "Observation" };
static const int   BED_CAPACITY[3] = { 5, 8, 6 };      // fixed capacities
static const int   MAX_L2_IN_ICU = 3;                // max ICU beds Level 2 patients may occupy at once
// true  = when the ICU is full and a Level 1 patient waits, the program ASKS (OK / Cancel)
//         before moving a Level 2 patient from ICU to Ward.
// false = strictly the exam text: no transfers at all, the Level 1 patient just waits + warning.
static const bool ENABLE_TRANSFER_PROMPT = true;
// Which bed types each level may use (in order of preference) - shown in the GUI
static string eligibleText(int level)
{
    switch (level) {
    case 1:  return "ICU";
    case 2:  return "ICU -> Ward";
    case 3:  return "Ward -> Observation";
    default: return "Observation";
    }
}
// Returns triage level 1..5 (1 = most critical). Checked from worst to mildest.
static int classify(double hr, double sbp, double spo2, double temp)
{
    // Level 1: life threatening
    if (spo2 < 90 || sbp < 90 || hr > 130 || hr < 40 || temp > 40 || temp < 35) return 1;
    // Level 2: emergent
    if (spo2 < 94 || sbp < 100 || hr > 110 || temp > 39) return 2;
    // Level 3: urgent
    if (spo2 < 96 || hr > 100 || temp > 38) return 3;
    // Level 4: less urgent (mildly abnormal)
    if (hr > 90 || hr < 60 || sbp > 140 || sbp < 110 || spo2 < 98 || temp > 37.5 || temp < 36) return 4;
    // Level 5: all vitals normal
    return 5;
}
// Which specialty should look after this patient? Decided from the patient's main problem.
static string suggestSpecialty(int level, double hr, double sbp, double spo2, double temp, string& why)
{
    if (level == 1) {
        why = "critical patient";
        return "ICU / Critical Care";
    }
    if (spo2 < 94) {
        why = "low oxygen";
        return "ICU / Critical Care";
    }
    if (hr > 100 || hr < 50 || sbp < 100 || sbp > 140) {
        why = "heart rate / blood pressure";
        return "Cardiology";
    }
    why = (temp > 38 || temp < 36) ? "temperature problem" : "general case";
    return "Emergency Medicine";
}
// ======================================================================
// 2) LOGIC
// ======================================================================
static tm localTm(time_t t)                 // thread-safe local time, works with MSVC and GCC
{
    tm r{};
#ifdef _WIN32
    localtime_s(&r, &t);
#else
    localtime_r(&t, &r);
#endif
    return r;
}
static string fmtTime(time_t t, const char* fmt)
{
    char buf[64];
    tm p = localTm(t);
    strftime(buf, sizeof buf, fmt, &p);
    return buf;
}
// Today at HH:MM exactly as typed (no guessing), so the FCFS order is always predictable.
static time_t todayAt(int h, int m)
{
    tm t = localTm(time(nullptr));
    t.tm_hour = h; t.tm_min = m; t.tm_sec = 0; t.tm_isdst = -1;
    return mktime(&t);
}
enum Status { WAITING, ADMITTED, DISCHARGED };
struct Patient {
    string name, id;
    int    age = 0;
    time_t arrival = 0;
    double hr = 0, sbp = 0, spo2 = 0, temp = 0;
    int    level = 5;
    Status status = WAITING;
    int    bed = -1;            // index in BED_NAMES when admitted
    string reason;
    string doctor;              // attending doctor label: "Dr. X (Specialty)"
    bool   transferAsked = false;   // user was already asked about a transfer for this Level 1 patient
};
struct Doctor {
    string id, name, spec, status, unit;     // status: Available / Busy / On-Call
};
// Item stored in the priority queue
struct QItem {
    int    level;
    time_t arrival;
    int    seq;                 // tie-breaker so ordering is always strict
    string id;
};
// "greater" comparator -> priority_queue top() = lowest level, then earliest arrival (FCFS)
struct QCmp {
    bool operator()(const QItem& a, const QItem& b) const {
        return tie(a.level, a.arrival, a.seq) > tie(b.level, b.arrival, b.seq);
    }
};
class ERSystem {
public:
    map<string, Patient> patients;                        // id -> patient (discharged ones stay here as history)
    priority_queue<QItem, vector<QItem>, QCmp> queue;     // waiting patients
    vector<string> beds[3];                               // ids of patients in each bed type
    vector<string> log;                                   // allocation / event log
    vector<Doctor> doctors;
    // Set by the GUI. Called as: confirmTransfer(level1Patient, level2Patient) -> true = OK, false = Cancel.
    // If it is empty, no transfer is ever offered (strict exam behaviour).
    function<bool(const Patient&, const Patient&)> confirmTransfer;
    ERSystem()
    {
        doctors = {
            { "DOC-01", "Dr. Ahmed Mansour",     "Emergency Medicine", "Available", "ER Triage" },
            { "DOC-02", "Dr. Salma El-Sayed",    "ICU / Critical Care", "Available", "ICU Station A" },
            { "DOC-03", "Dr. Tarek Hassan",      "Cardiology",         "Available", "Cardiac Care" },
            { "DOC-04", "Dr. Karim Nabil",       "Neurosurgery",       "On-Call",   "OR Suite 2" },
            { "DOC-05", "Dr. Mona Abdelrahman",  "General Surgery",    "Available", "Surgical Wing" },
            { "DOC-06", "Dr. Youssef Adel",      "Orthopedics",        "Available", "Trauma Unit" },
            { "DOC-07", "Dr. Huda Farouk",       "Anesthesiology",     "Available", "OR Support" },
            { "DOC-08", "Dr. Omar El-Shazly",    "Emergency Medicine", "Available", "ER Fast Track" }
        };
    }
    int freeCount(int b) const { return BED_CAPACITY[b] - (int)beds[b].size(); }
    int l2InIcu() const {
        int n = 0;
        for (const string& id : beds[ICU])
            if (patients.at(id).level == 2) n++;
        return n;
    }
    // ---------- doctors ----------
    static string docLabel(const Doctor& d) { return d.name + " (" + d.spec + ")"; }
    // number of ACTIVE (waiting or admitted) patients assigned to this doctor
    int docLoad(const string& label) const
    {
        int n = 0;
        for (const auto& kv : patients)
            if (kv.second.status != DISCHARGED && kv.second.doctor == label) n++;
        return n;
    }
    // best doctor of a specialty: Available first, then On-Call; the one with the fewest active patients wins
    string pickDoctor(const string& spec) const
    {
        auto choose = [&](const string& sp, const string& st) -> const Doctor* {
            const Doctor* best = nullptr;
            int bestLoad = 1 << 30;
            for (const Doctor& d : doctors) {
                if (d.spec != sp || d.status != st) continue;
                int load = docLoad(docLabel(d));
                if (load < bestLoad) { best = &d; bestLoad = load; }
            }
            return best;
            };
        const Doctor* d = choose(spec, "Available");
        if (!d) d = choose(spec, "On-Call");
        if (!d) d = choose("Emergency Medicine", "Available");   // nobody of that specialty -> ER doctor
        if (!d && !doctors.empty()) d = &doctors[0];
        return d ? docLabel(*d) : string();
    }
    // ---------- bed suitability rules (pure: does NOT change anything) ----------
    bool chooseBed(const Patient& p, int& bed, string& reason) const
    {
        bool icuFree = freeCount(ICU) > 0;
        switch (p.level) {
        case 1:
            if (icuFree) { bed = ICU; reason = "preferred bed (Level 1 requires ICU)"; return true; }
            return false;
        case 2:
            if (icuFree && l2InIcu() < MAX_L2_IN_ICU) {
                bed = ICU; reason = "preferred bed (ICU)"; return true;
            }
            if (freeCount(WARD) > 0) {
                bed = WARD;
                if (icuFree)   // ICU has space but the Level-2 limit blocks it
                    reason = "limit applied (Level 2 limit of " + to_string(MAX_L2_IN_ICU) + " ICU beds reached -> Ward)";
                else
                    reason = "fallback bed (ICU full -> Ward)";
                return true;
            }
            return false;
        case 3:
            if (freeCount(WARD) > 0) { bed = WARD; reason = "preferred bed (Ward)"; return true; }
            if (freeCount(OBS) > 0) { bed = OBS;  reason = "fallback bed (Ward full -> Observation)"; return true; }
            return false;
        default:   // Levels 4 and 5
            if (freeCount(OBS) > 0) { bed = OBS;  reason = "preferred bed (Observation)"; return true; }
            return false;
        }
    }
    // ---------- serve the priority queue ----------
    // Lowest level / earliest arrival first. Anyone who can't be placed stays waiting.
    void allocateWaiting()
    {
        vector<QItem> remaining;
        while (!queue.empty()) {
            QItem it = queue.top();
            queue.pop();
            Patient& p = patients[it.id];
            int bed; string reason;
            if (chooseBed(p, bed, reason)) {
                place(p, bed, reason);
            }
            else if (p.level == 1 && askTransferForLevel1(p)) {
                // the user approved: an ICU bed is free now
                place(p, ICU, "preferred bed (Level 1 took the ICU bed freed by an approved transfer)");
            }
            else {
                remaining.push_back(it);          // keep waiting, continue with the next patient
            }
        }
        for (const QItem& it : remaining) queue.push(it);
    }

    // ---------- public operations ----------
    // doctorChoice: "" = automatic (by the patient's problem), otherwise the chosen doctor label.
    void addPatient(const string& name, const string& id, int age, time_t arrival,
        double hr, double sbp, double spo2, double temp,
        const string& doctorChoice, vector<string>& warnings)
    {
        // Only an ACTIVE patient blocks an ID. A discharged patient's ID can be used again.
        auto old = patients.find(id);
        if (old != patients.end() && old->second.status != DISCHARGED)
            throw runtime_error("Patient ID " + id + " is already active (waiting or admitted).");
        Patient p;
        p.name = name; p.id = id; p.age = age; p.arrival = arrival;
        p.hr = hr; p.sbp = sbp; p.spo2 = spo2; p.temp = temp;
        p.level = classify(hr, sbp, spo2, temp);
        string why;
        string spec = suggestSpecialty(p.level, hr, sbp, spo2, temp, why);
        string docNote;
        if (doctorChoice.empty()) {
            p.doctor = pickDoctor(spec);
            docNote = "auto-routed to " + spec + " (" + why + ")";
        }
        else {
            p.doctor = doctorChoice;
            docNote = "chosen manually";
        }
        patients[id] = p;
        queue.push(QItem{ p.level, p.arrival, seqCounter++, id });
        addLog("REGISTERED " + name + " (ID " + id + ") -> Triage Level " + to_string(p.level));
        addLog("DOCTOR " + p.doctor + " assigned to " + name + " - " + docNote);
        allocateWaiting();
        const Patient& q = patients[id];
        if (q.status == WAITING) {
            if (q.level == 1) {
                warnings.push_back("WARNING: Level 1 patient " + name + " (ID " + id +
                    ") cannot be placed - no ICU bed available!");
                addLog("WARNING Level 1 patient " + name + " (ID " + id + ") could NOT be placed (ICU full)");
            }
            else {
                addLog("WAITING " + name + " (ID " + id + ", Level " + to_string(q.level) +
                    ") - no suitable bed free now");
            }
        }
    }
    void discharge(const string& id)
    {
        auto it = patients.find(id);
        if (it == patients.end() || it->second.status != ADMITTED)
            throw runtime_error("Selected patient is not currently admitted.");
        Patient& p = it->second;
        int b = p.bed;
        beds[b].erase(find(beds[b].begin(), beds[b].end(), id));
        p.status = DISCHARGED; p.bed = -1;
        addLog("DISCHARGED " + p.name + " (ID " + id + ") - freed one " + BED_NAMES[b] + " bed");
        addLog(string("Offering freed ") + BED_NAMES[b] + " bed to the next eligible waiting patient...");
        allocateWaiting();
    }
    // waiting patients in service order (copy the priority queue and pop it)
    vector<const Patient*> waitingSorted() const
    {
        vector<const Patient*> out;
        auto copy = queue;
        while (!copy.empty()) { out.push_back(&patients.at(copy.top().id)); copy.pop(); }
        return out;
    }
private:
    int seqCounter = 0;
    void addLog(const string& msg) { log.push_back("[" + fmtTime(time(nullptr), "%H:%M:%S") + "] " + msg); }
    void place(Patient& p, int bed, const string& reason)
    {
        beds[bed].push_back(p.id);
        p.status = ADMITTED; p.bed = bed; p.reason = reason;
        addLog("ALLOCATED " + p.name + " (ID " + p.id + ", Level " + to_string(p.level) +
            ") -> " + BED_NAMES[bed] + " bed | " + reason);
    }
    // ICU is full and a Level 1 patient is waiting. If a Level 2 patient in the ICU could move to a free
    // Ward bed, ASK the user. OK -> the Level 2 patient is moved (returns true, ICU has a free bed).
    // Cancel -> nothing moves (returns false) and we never ask again for this same Level 1 patient.
    bool askTransferForLevel1(Patient& l1)
    {
        if (!confirmTransfer || l1.transferAsked) return false;
        if (freeCount(WARD) <= 0) return false;                       // nowhere to move him

        Patient* victim = nullptr;                                     // most recently admitted Level 2 in ICU
        for (auto it = beds[ICU].rbegin(); it != beds[ICU].rend(); ++it) {
            Patient& c = patients[*it];
            if (c.level == 2) { victim = &c; break; }
        }
        if (!victim) return false;
        l1.transferAsked = true;
        addLog("TRANSFER OFFERED: move Level 2 " + victim->name + " (ID " + victim->id +
            ") ICU -> Ward to free an ICU bed for Level 1 " + l1.name + " (ID " + l1.id + ")");
        if (!confirmTransfer(l1, *victim)) {
            addLog("TRANSFER DECLINED by user: " + victim->name + " stays in ICU, Level 1 " + l1.name + " keeps waiting");
            return false;
        }
        beds[ICU].erase(find(beds[ICU].begin(), beds[ICU].end(), victim->id));
        beds[WARD].push_back(victim->id);
        victim->bed = WARD;
        victim->reason = "moved to Ward (transfer approved to free an ICU bed for a Level 1)";
        addLog("TRANSFER APPROVED by user: " + victim->name + " (ID " + victim->id + ") moved ICU -> Ward");
        return true;
    }
};
// ======================================================================
// 3) GUI (Win32) - Gemini-style header, KPI cards, tabs
// ======================================================================
#ifndef ER_LOGIC_ONLY
// ---------- layout constants ----------
static const int HDR_H = 70, KPI_Y = 79, KPI_H = 74, BAN_Y = 159, BAN_H = 24, TOP_H = 187, TAB_Y = 189;
enum {
    IDC_DEMO = 1001, IDC_TAB, IDC_STATUS, IDT_CLK,
    ID_NAME = 101, ID_PID, ID_AGE, ID_ARRIVAL, ID_HR, ID_SBP, ID_SPO2, ID_TEMP, ID_DOC,
    ID_ADD = 201, ID_CLEAR, ID_DISCHARGE,
    ID_BADGE = 301, ID_ELIG, ID_DSUG, ID_NOTE, ID_ROUTE,
    ID_LV_ADMIT = 401, ID_LV_Q, ID_LV_DOC, ID_LOG,
    ID_DOC_FLT = 501, ID_DOC_NM, ID_DOC_SP, ID_ADD_DOC, ID_TOG_DOC
};
static ERSystem g_sys;
static bool     g_ready = false;
static int      g_prevLvl = 0;               // triage level shown in the live preview badge
static bool     g_bannerRed = false;
static wstring  g_bannerText;
static size_t   g_logShown = 0;
static vector<int> g_docIdx;                 // row in the doctors list -> index in g_sys.doctors
static HWND g_wnd, g_tab, g_sb, g_btnDemo, g_pan[3];
static HWND g_edName, g_edPid, g_edAge, g_edArr, g_edHR, g_edSBP, g_edSpO2, g_edTmp, g_cbDoc;
static HWND g_lblBadge, g_lblElig, g_lblDsug;
static HWND g_btnDisch, g_lvAdmit, g_lvQ, g_log;
static HWND g_cbDocFlt, g_edDocNm, g_cbDocSp, g_lvDoc, g_lblRoute;
// Panel frames (replace GROUPBOX controls: they flash dark and lag when switching tabs)
struct Frame { int panel; RECT r; const wchar_t* title; };
static vector<Frame> g_frames;
static int g_frReg = -1, g_frAdmit = -1, g_frQ = -1;
static int addFrame(int panel, int x, int y, int w, int h, const wchar_t* title)
{
    Frame f; f.panel = panel; f.r.left = x; f.r.top = y; f.r.right = x + w; f.r.bottom = y + h; f.title = title;
    g_frames.push_back(f);
    return (int)g_frames.size() - 1;
}
static void setFrame(int i, int x, int y, int w, int h)
{
    g_frames[i].r.left = x; g_frames[i].r.top = y; g_frames[i].r.right = x + w; g_frames[i].r.bottom = y + h;
}
static HFONT  g_fNorm, g_fBold, g_fTitle, g_fSub, g_fKpi, g_fSm, g_fMono, g_fVerse;
static HBRUSH g_brBg, g_brLogBg, g_brTr[6];
// ---------- colors ----------
static const COLORREF CLR_BG = RGB(241, 245, 249);
static const COLORREF CLR_TEXT_DARK = RGB(30, 41, 59);
static const COLORREF CLR_TEXT_MUTED = RGB(100, 116, 139);
static const COLORREF CLR_LOG_BG = RGB(30, 41, 59);
static const COLORREF CLR_LOG_FG = RGB(125, 211, 252);
static COLORREF triageBg(int l)
{
    static const COLORREF c[] = { RGB(226,232,240), RGB(254,202,202), RGB(254,215,170), RGB(254,240,138), RGB(187,247,208), RGB(186,230,253) };
    return c[max(0, min(l, 5))];
}
static COLORREF triageFg(int l)
{
    static const COLORREF c[] = { RGB(71,85,105), RGB(127,29,29), RGB(124,45,18), RGB(113,63,18), RGB(20,83,45), RGB(12,74,110) };
    return c[max(0, min(l, 5))];
}
static wstring levelLbl(int l)
{
    static const wchar_t* s[] = { L"-", L"L1 - CRITICAL", L"L2 - EMERGENT", L"L3 - URGENT", L"L4 - LESS URGENT", L"L5 - NON-URGENT" };
    return s[max(0, min(l, 5))];
}
// ---------- string helpers (the logic uses UTF-8 std::string, the GUI uses wide strings) ----------
static wstring W(const string& s)
{
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}
static string U(const wstring& w)
{
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
static string pad2(int n) { char b[16]; snprintf(b, sizeof b, "%02d", n); return b; }
static string getText(HWND h)                        // trimmed UTF-8 text of an edit box
{
    int n = GetWindowTextLengthW(h);
    if (n <= 0) return "";
    wstring w(n + 1, 0);
    GetWindowTextW(h, &w[0], n + 1);
    w.resize(n);
    string s = U(w);
    size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == string::npos ? "" : s.substr(a, b - a + 1);
}
static wstring getCbTxt(HWND h)
{
    int i = (int)SendMessageW(h, CB_GETCURSEL, 0, 0);
    if (i == CB_ERR) return L"";
    int n = (int)SendMessageW(h, CB_GETLBTEXTLEN, i, 0);
    if (n <= 0) return L"";
    wstring s(n + 1, 0);
    SendMessageW(h, CB_GETLBTEXT, i, (LPARAM)&s[0]);
    s.resize(n);
    return s;
}
static bool parseDouble(const string& s, double& v)
{
    if (s.empty()) return false;
    char* e; v = strtod(s.c_str(), &e);
    return *e == '\0';
}
// ---------- control helpers ----------
static HWND mk(const wchar_t* cls, const wchar_t* txt, DWORD st, DWORD ex, int x, int y, int w, int h,
    HWND parent, int id, HFONT f = nullptr)
{
    HWND c = CreateWindowExW(ex, cls, txt, st | WS_CHILD | WS_VISIBLE, x, y, w, h, parent,
        (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)(f ? f : g_fNorm), TRUE);
    return c;
}
static HWND mkLV(HWND parent, int id, int x, int y, int w, int h, initializer_list<pair<const wchar_t*, int>> cols)
{
    HWND lv = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        x, y, w, h, parent, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    SendMessageW(lv, WM_SETFONT, (WPARAM)g_fNorm, TRUE);
    int i = 0;
    for (const auto& c : cols) {
        LVCOLUMNW col = {};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = const_cast<wchar_t*>(c.first);
        col.cx = c.second;
        col.iSubItem = i;
        ListView_InsertColumn(lv, i, &col);
        i++;
    }
    return lv;
}
static void addRow(HWND lv, int level, const vector<wstring>& cells)
{
    LVITEMW it = {};
    it.mask = LVIF_TEXT | LVIF_PARAM;
    it.iItem = ListView_GetItemCount(lv);
    it.lParam = level;
    it.pszText = const_cast<wchar_t*>(cells[0].c_str());
    int idx = (int)SendMessageW(lv, LVM_INSERTITEMW, 0, (LPARAM)&it);
    for (size_t j = 1; j < cells.size(); j++) {
        LVITEMW s = {};
        s.iSubItem = (int)j;
        s.pszText = const_cast<wchar_t*>(cells[j].c_str());
        SendMessageW(lv, LVM_SETITEMTEXTW, idx, (LPARAM)&s);
    }
}
static void fillCb(HWND cb, initializer_list<const wchar_t*> items, int sel = 0)
{
    for (const wchar_t* s : items) SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)s);
    SendMessageW(cb, CB_SETCURSEL, sel, 0);
}
static void setHint(HWND h, const wchar_t* hint) { SendMessageW(h, EM_SETCUEBANNER, FALSE, (LPARAM)hint); }
// Asked by ERSystem when a Level 1 patient needs an ICU bed that only a Level 2 transfer can free.
static bool askUserTransfer(const Patient& l1, const Patient& l2)
{
    wstring msg = L"The ICU is full and Level 1 patient " + W(l1.name) + L" (ID " + W(l1.id) + L") needs an ICU bed.\n\n"
        L"Move Level 2 patient " + W(l2.name) + L" (ID " + W(l2.id) + L") from ICU to a Ward bed?\n\n"
        L"OK  =  move him to Ward and admit the Level 1 patient to ICU\n"
        L"Cancel  =  keep everyone where they are (the Level 1 patient keeps waiting)";
    return MessageBoxW(g_wnd, msg.c_str(), L"Transfer Level 2 patient?",
        MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) == IDOK;
}
// ---------- owner-drawn colored buttons ----------
static int darker(int v) { return v > 30 ? v - 30 : 0; }
static void drawStyledButton(LPDRAWITEMSTRUCT dis)
{
    COLORREF bg = RGB(2, 132, 199);
    COLORREF corner = CLR_BG;
    switch (dis->CtlID) {
    case ID_ADD:       bg = RGB(2, 132, 199);   break;
    case IDC_DEMO:     bg = RGB(13, 148, 136);  corner = RGB(15, 23, 42); break;   // sits on the dark header
    case ID_DISCHARGE: bg = RGB(220, 38, 38);   break;
    case ID_CLEAR:     bg = RGB(100, 116, 139); break;
    case ID_ADD_DOC:   bg = RGB(13, 148, 136);  break;
    case ID_TOG_DOC:   bg = RGB(100, 116, 139); break;
    }
    if (dis->itemState & ODS_SELECTED)
        bg = RGB(darker(GetRValue(bg)), darker(GetGValue(bg)), darker(GetBValue(bg)));
    HBRUSH cb = CreateSolidBrush(corner);
    FillRect(dis->hDC, &dis->rcItem, cb);
    DeleteObject(cb);
    HBRUSH br = CreateSolidBrush(bg);
    HPEN pen = CreatePen(PS_SOLID, 1, bg);
    HGDIOBJ oldBr = SelectObject(dis->hDC, br);
    HGDIOBJ oldPen = SelectObject(dis->hDC, pen);
    RoundRect(dis->hDC, dis->rcItem.left, dis->rcItem.top, dis->rcItem.right, dis->rcItem.bottom, 8, 8);
    SelectObject(dis->hDC, oldBr);
    SelectObject(dis->hDC, oldPen);
    DeleteObject(br);
    DeleteObject(pen);
    wchar_t text[96];
    GetWindowTextW(dis->hwndItem, text, 96);
    SetBkMode(dis->hDC, TRANSPARENT);
    SetTextColor(dis->hDC, RGB(255, 255, 255));
    HGDIOBJ oldFont = SelectObject(dis->hDC, g_fBold);
    DrawTextW(dis->hDC, text, -1, &dis->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dis->hDC, oldFont);
    if (dis->itemState & ODS_FOCUS) {
        RECT f = dis->rcItem;
        InflateRect(&f, -4, -4);
        DrawFocusRect(dis->hDC, &f);
    }
}
// ---------- header, KPI cards, alert banner (painted by us, double-buffered) ----------
static void drawCard(HDC dc, RECT rc, COLORREF acc, const wchar_t* title, const wstring& val, const wstring& sub,
    int bv = -1, int bm = 1)
{
    HBRUSH wb = CreateSolidBrush(RGB(255, 255, 255));
    HPEN bp = CreatePen(PS_SOLID, 1, RGB(203, 213, 225));
    HGDIOBJ ob = SelectObject(dc, wb), op = SelectObject(dc, bp);
    Rectangle(dc, rc.left, rc.top, rc.right, rc.bottom);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(wb); DeleteObject(bp);
    RECT top = { rc.left + 1, rc.top + 1, rc.right - 1, rc.top + 5 };
    HBRUSH ab = CreateSolidBrush(acc);
    FillRect(dc, &top, ab);
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, g_fSm);  SetTextColor(dc, RGB(100, 116, 139));
    RECT r1 = { rc.left + 10, rc.top + 9, rc.right - 8, rc.top + 23 };
    DrawTextW(dc, title, -1, &r1, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, g_fKpi); SetTextColor(dc, RGB(15, 23, 42));
    RECT r2 = { rc.left + 10, rc.top + 23, rc.right - 8, rc.top + 45 };
    DrawTextW(dc, val.c_str(), -1, &r2, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, g_fSm);  SetTextColor(dc, RGB(71, 85, 105));
    RECT r3 = { rc.left + 10, rc.top + 45, rc.right - 8, rc.top + 59 };
    DrawTextW(dc, sub.c_str(), -1, &r3, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (bv >= 0 && bm > 0) {
        RECT bg = { rc.left + 10, rc.top + 62, rc.right - 10, rc.top + 69 };
        HBRUSH gb = CreateSolidBrush(RGB(226, 232, 240));
        FillRect(dc, &bg, gb);
        DeleteObject(gb);
        int fw = (int)((double)bv / bm * (bg.right - bg.left));
        RECT fg = { bg.left, bg.top, bg.left + min(fw, (int)(bg.right - bg.left)), bg.bottom };
        FillRect(dc, &fg, ab);
    }
    DeleteObject(ab);
}
static void paintTopArea(HWND hwnd, HDC winDC)
{
    RECT rc; GetClientRect(hwnd, &rc);
    int W_ = rc.right, H_ = TOP_H;
    HDC dc = CreateCompatibleDC(winDC);
    HBITMAP bmp = CreateCompatibleBitmap(winDC, W_, H_);
    HGDIOBJ ob = SelectObject(dc, bmp);
    RECT all = { 0, 0, W_, H_ };
    FillRect(dc, &all, g_brBg);
    // header
    RECT hdr = { 0, 0, W_, HDR_H }, ln = { 0, HDR_H, W_, HDR_H + 3 };
    HBRUSH nb = CreateSolidBrush(RGB(15, 23, 42)), cb = CreateSolidBrush(RGB(14, 165, 233));
    FillRect(dc, &hdr, nb); FillRect(dc, &ln, cb);
    DeleteObject(nb); DeleteObject(cb);
    SetBkMode(dc, TRANSPARENT);
    // verse (prominent, centered) + team names under it
    SelectObject(dc, g_fVerse); SetTextColor(dc, RGB(255, 255, 255));
    RECT rv = { 18, 2, W_ - 440, 46 };
    DrawTextW(dc, HDR_VERSE, -1, &rv, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, g_fSub); SetTextColor(dc, RGB(186, 200, 220));
    RECT rn = { 18, 48, W_ - 18, 67 };
    DrawTextW(dc, HDR_TEAM, -1, &rn, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    // live clock
    SelectObject(dc, g_fBold); SetTextColor(dc, RGB(56, 189, 248));
    wstring clk = W(fmtTime(time(nullptr), "%Y-%m-%d  |  %I:%M:%S %p"));
    RECT rk = { W_ - 425, 18, W_ - 205, 40 };
    DrawTextW(dc, clk.c_str(), -1, &rk, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
    // KPI cards
    int icu = (int)g_sys.beds[ICU].size(), wrd = (int)g_sys.beds[WARD].size(), obs = (int)g_sys.beds[OBS].size();
    int qs = (int)g_sys.queue.size(), l2 = g_sys.l2InIcu();
    int docAvail = 0;
    for (const Doctor& d : g_sys.doctors) if (d.status == "Available") docAvail++;
    int docTotal = (int)g_sys.doctors.size();
    int m = 12, g = 10, cw = (W_ - m * 2 - g * 4) / 5;
    auto cR = [&](int i) -> RECT { RECT r = { m + i * (cw + g), KPI_Y, m + i * (cw + g) + cw, KPI_Y + KPI_H }; return r; };
    drawCard(dc, cR(0), RGB(2, 132, 199), L"ER ACTIVE CASES", to_wstring(icu + wrd + obs + qs) + L" Cases",
        L"Waiting in queue: " + to_wstring(qs));
    drawCard(dc, cR(1), RGB(220, 38, 38), L"ICU BEDS", to_wstring(icu) + L" / " + to_wstring(BED_CAPACITY[ICU]) + L" Used",
        L"Level-2 in ICU: " + to_wstring(l2) + L" / " + to_wstring(MAX_L2_IN_ICU), icu, BED_CAPACITY[ICU]);
    drawCard(dc, cR(2), RGB(217, 119, 6), L"WARD BEDS", to_wstring(wrd) + L" / " + to_wstring(BED_CAPACITY[WARD]) + L" Used",
        L"Free: " + to_wstring(BED_CAPACITY[WARD] - wrd), wrd, BED_CAPACITY[WARD]);
    drawCard(dc, cR(3), RGB(22, 163, 74), L"OBSERVATION BEDS", to_wstring(obs) + L" / " + to_wstring(BED_CAPACITY[OBS]) + L" Used",
        L"Free: " + to_wstring(BED_CAPACITY[OBS] - obs), obs, BED_CAPACITY[OBS]);
    drawCard(dc, cR(4), RGB(124, 58, 237), L"DOCTORS AVAILABLE", to_wstring(docAvail) + L" / " + to_wstring(docTotal),
        L"Busy / On-Call: " + to_wstring(docTotal - docAvail), docAvail, max(1, docTotal));
    // Level 1 alert banner
    RECT ban = { m, BAN_Y, W_ - m, BAN_Y + BAN_H };
    HBRUSH bb = CreateSolidBrush(g_bannerRed ? RGB(220, 38, 38) : RGB(16, 185, 129));
    FillRect(dc, &ban, bb);
    DeleteObject(bb);
    SelectObject(dc, g_fBold); SetTextColor(dc, RGB(255, 255, 255));
    RECT bt = { m + 8, BAN_Y, W_ - m - 8, BAN_Y + BAN_H };
    DrawTextW(dc, g_bannerText.c_str(), -1, &bt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    BitBlt(winDC, 0, 0, W_, H_, dc, 0, 0, SRCCOPY);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
}
// ---------- list-view coloring: zebra rows + colored Level cell + visible selection ----------
static LRESULT customDrawLV(LPNMLVCUSTOMDRAW cd)
{
    if (cd->nmcd.dwDrawStage == CDDS_PREPAINT)     return CDRF_NOTIFYITEMDRAW;
    if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
    if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
        UINT_PTR id = cd->nmcd.hdr.idFrom;
        int r = (int)cd->nmcd.dwItemSpec, c = cd->iSubItem;
        bool sel = ListView_GetItemState(cd->nmcd.hdr.hwndFrom, r, LVIS_SELECTED) != 0;
        cd->clrText = RGB(15, 23, 42);
        cd->clrTextBk = sel ? RGB(191, 219, 254) : ((r % 2) ? RGB(248, 250, 252) : RGB(255, 255, 255));
        int lvl = (int)cd->nmcd.lItemlParam;
        if ((id == ID_LV_ADMIT && c == 3) || (id == ID_LV_Q && c == 4)) {
            cd->clrTextBk = triageBg(lvl);
            cd->clrText = triageFg(lvl);
        }
        else if (id == ID_LV_DOC && c == 3 && r < (int)g_docIdx.size()) {
            cd->clrText = g_sys.doctors[g_docIdx[r]].status == "Available" ? RGB(21, 128, 61) : RGB(194, 65, 12);
        }
        return CDRF_NEWFONT;
    }
    return CDRF_DODEFAULT;
}
// ---------- build the three tabs ----------
static void buildTabs()
{
    // ===== Tab 0: ER Triage & Beds =====
    HWND p = g_pan[0];
    g_frReg = addFrame(0, 8, 4, 345, 378, L"New Patient Registration");
    struct Row { const wchar_t* label; HWND* h; int id; const wchar_t* hint; } rows[] = {
        { L"Patient Name:",  &g_edName, ID_NAME,    L"Full name" },
        { L"Patient ID:",    &g_edPid,  ID_PID,     L"e.g. P101" },
        { L"Age (years):",   &g_edAge,  ID_AGE,     L"Whole number, e.g. 45" },
        { L"Arrival (HH:MM):", &g_edArr, ID_ARRIVAL, L"Empty = current time" },
        { L"Heart Rate:",    &g_edHR,   ID_HR,      L"bpm (e.g. 78)" },
        { L"Systolic BP:",   &g_edSBP,  ID_SBP,     L"mmHg (e.g. 120)" },
        { L"SpO2:",          &g_edSpO2, ID_SPO2,    L"% (e.g. 98)" },
        { L"Temperature:",   &g_edTmp,  ID_TEMP,    L"Celsius (e.g. 36.8)" },
    };
    for (int i = 0; i < 8; i++) {
        int y = 22 + i * 25;
        mk(L"STATIC", rows[i].label, SS_LEFT | SS_NOPREFIX, 0, 20, y + 2, 125, 18, p, 0);
        *rows[i].h = mk(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, 150, y, 190, 21, p, rows[i].id);
        setHint(*rows[i].h, rows[i].hint);
    }
    mk(L"STATIC", L"Attending Doctor:", SS_LEFT | SS_NOPREFIX, 0, 20, 22 + 8 * 25 + 2, 125, 18, p, 0);
    g_cbDoc = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0, 150, 22 + 8 * 25, 190, 220, p, ID_DOC);
    SendMessageW(g_cbDoc, CB_SETDROPPEDWIDTH, 330, 0);
    g_lblBadge = mk(L"STATIC", L"Enter vital signs to classify...", SS_CENTER | SS_CENTERIMAGE | SS_NOPREFIX | WS_BORDER,
        0, 20, 250, 320, 24, p, ID_BADGE, g_fBold);
    g_lblElig = mk(L"STATIC", L"Waiting for HR, BP, SpO2 and Temperature", SS_CENTER | SS_NOPREFIX, 0, 20, 277, 320, 15, p, ID_ELIG, g_fSm);
    g_lblDsug = mk(L"STATIC", L"", SS_CENTER | SS_NOPREFIX, 0, 20, 294, 320, 15, p, ID_DSUG, g_fSm);
    mk(L"BUTTON", L"Add Patient", BS_OWNERDRAW | WS_TABSTOP, 0, 20, 316, 320, 30, p, ID_ADD, g_fBold);
    mk(L"BUTTON", L"Clear Form", BS_OWNERDRAW | WS_TABSTOP, 0, 20, 350, 320, 26, p, ID_CLEAR, g_fBold);
    mk(L"STATIC", L"Notes:  empty arrival = current time (HH:MM).\r\n"
        L"Beds: ICU 5 | Ward 8 | Obs 6 - max Level-2 in ICU: 3.\r\n"
        L"ICU full + Level 1 waiting: the program asks (OK / Cancel) before moving a Level 2 patient to Ward.",
        SS_LEFT | SS_NOPREFIX, 0, 14, 386, 335, 58, p, ID_NOTE, g_fSm);
    g_frAdmit = addFrame(0, 365, 8, 800, 200, L"Admitted Patients (double-click a row to discharge)");
    g_btnDisch = mk(L"BUTTON", L"Discharge Selected Patient", BS_OWNERDRAW | WS_TABSTOP, 0, 900, 24, 250, 26, p, ID_DISCHARGE, g_fBold);
    g_lvAdmit = mkLV(p, ID_LV_ADMIT, 375, 56, 780, 140,
        { { L"Name", 130 },{ L"ID", 70 },{ L"Age", 45 },{ L"Level", 115 },{ L"Bed", 90 },{ L"Doctor", 230 },{ L"Allocation Reason", 330 } });
    g_frQ = addFrame(0, 365, 220, 800, 200, L"Waiting Queue (Priority: Critical Level First -> FCFS)");
    g_lvQ = mkLV(p, ID_LV_Q, 375, 242, 780, 170,
        { { L"#", 40 },{ L"Name", 130 },{ L"ID", 70 },{ L"Age", 45 },{ L"Level", 115 },{ L"Arrival", 70 },{ L"Doctor", 230 },{ L"Eligible Beds", 180 } });
    // ===== Tab 1: Event Log =====
    p = g_pan[1];
    g_log = mk(L"EDIT", L"", WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, WS_EX_CLIENTEDGE, 12, 12, 1000, 400, p, ID_LOG, g_fMono);
    SendMessageW(g_log, EM_SETLIMITTEXT, 1000000, 0);
    // ===== Tab 2: Doctors & Specialties =====
    p = g_pan[2];
    mk(L"STATIC", L"Filter Specialty:", SS_LEFT | SS_NOPREFIX, 0, 14, 16, 105, 22, p, 0, g_fBold);
    g_cbDocFlt = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0, 122, 12, 180, 220, p, ID_DOC_FLT);
    fillCb(g_cbDocFlt, { L"All Specialties", L"Emergency Medicine", L"ICU / Critical Care", L"Cardiology", L"Neurosurgery",
                         L"General Surgery", L"Orthopedics", L"Anesthesiology" });
    mk(L"STATIC", L"Add Doctor:", SS_LEFT | SS_NOPREFIX, 0, 320, 16, 80, 22, p, 0, g_fBold);
    g_edDocNm = mk(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, 405, 13, 190, 24, p, ID_DOC_NM);
    setHint(g_edDocNm, L"Dr. full name");
    g_cbDocSp = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0, 602, 12, 175, 220, p, ID_DOC_SP);
    fillCb(g_cbDocSp, { L"Emergency Medicine", L"ICU / Critical Care", L"Cardiology", L"Neurosurgery",
                        L"General Surgery", L"Orthopedics", L"Anesthesiology" });
    mk(L"BUTTON", L"Add Doctor", BS_OWNERDRAW | WS_TABSTOP, 0, 785, 11, 105, 28, p, ID_ADD_DOC, g_fBold);
    mk(L"BUTTON", L"Switch Selected Status", BS_OWNERDRAW | WS_TABSTOP, 0, 900, 11, 180, 28, p, ID_TOG_DOC, g_fBold);
    g_lblRoute = mk(L"STATIC", L"Auto routing:  critical patient or low SpO2 -> ICU / Critical Care  |  abnormal heart rate or blood pressure -> "
        L"Cardiology  |  everything else -> Emergency Medicine.  The Available doctor with the fewest patients is chosen.",
        SS_LEFT | SS_NOPREFIX, 0, 14, 46, 1100, 18, p, ID_ROUTE, g_fSm);
    g_lvDoc = mkLV(p, ID_LV_DOC, 12, 70, 1000, 400,
        { { L"Doctor ID", 90 },{ L"Doctor Name", 230 },{ L"Specialty", 210 },{ L"Status", 120 },{ L"Unit / Assignment", 220 },{ L"Active Patients", 120 } });
}
static void layoutUI(int cw, int ch)
{
    if (!g_ready) return;
    SendMessageW(g_sb, WM_SIZE, 0, 0);
    MoveWindow(g_btnDemo, cw - 196, 12, 180, 32, TRUE);
    int tw = max(400, cw - 24), th = max(300, ch - TAB_Y - 26);
    MoveWindow(g_tab, 12, TAB_Y, tw, th, TRUE);
    RECT rc = { 0, 0, tw, th };
    TabCtrl_AdjustRect(g_tab, FALSE, &rc);
    int pw = rc.right - rc.left, ph = rc.bottom - rc.top;
    for (int i = 0; i < 3; i++) MoveWindow(g_pan[i], rc.left, rc.top, pw, ph, TRUE);
    InvalidateRect(g_pan[0], nullptr, TRUE);
    // tab 0 - right side (admitted on top, waiting queue below)
    int rx = 365, rw = max(400, pw - rx - 10);
    int bh = (int)((ph - 24) * 0.5), qy = bh + 16, qh = max(140, ph - qy - 8);
    setFrame(g_frAdmit, rx, 8, rw, bh);
    MoveWindow(g_btnDisch, rx + rw - 260, 24, 250, 26, TRUE);
    MoveWindow(g_lvAdmit, rx + 10, 56, rw - 20, max(60, bh - 66), TRUE);
    setFrame(g_frQ, rx, qy, rw, qh);
    MoveWindow(g_lvQ, rx + 10, qy + 22, rw - 20, max(60, qh - 32), TRUE);
    // tab 1 - log
    MoveWindow(g_log, 12, 12, pw - 24, ph - 24, TRUE);
    // tab 2 - doctors
    MoveWindow(g_lvDoc, 12, 70, pw - 24, ph - 80, TRUE);
}
// ---------- live preview of the triage level while typing vitals ----------
static void updatePreview()
{
    if (!g_ready) return;
    double hr, sbp, spo2, tp;
    if (!parseDouble(getText(g_edHR), hr) || !parseDouble(getText(g_edSBP), sbp) ||
        !parseDouble(getText(g_edSpO2), spo2) || !parseDouble(getText(g_edTmp), tp)) {
        g_prevLvl = 0;
        SetWindowTextW(g_lblBadge, L"Enter vital signs to classify...");
        SetWindowTextW(g_lblElig, L"Waiting for HR, BP, SpO2 and Temperature");
        SetWindowTextW(g_lblDsug, L"");
        InvalidateRect(g_lblBadge, nullptr, TRUE);
        return;
    }
    int lv = classify(hr, sbp, spo2, tp);
    g_prevLvl = lv;
    string why;
    string spec = suggestSpecialty(lv, hr, sbp, spo2, tp, why);
    SetWindowTextW(g_lblBadge, (L"Calculated Triage: " + levelLbl(lv)).c_str());
    SetWindowTextW(g_lblElig, (L"Eligible beds: " + W(eligibleText(lv))).c_str());
    SetWindowTextW(g_lblDsug, (L"Auto doctor: " + W(spec) + L"  (" + W(why) + L")").c_str());
    InvalidateRect(g_lblBadge, nullptr, TRUE);
}
// ---------- refresh everything from the ERSystem ----------
static void refreshDoctorCombo()
{
    int prev = (int)SendMessageW(g_cbDoc, CB_GETCURSEL, 0, 0);
    wstring prevLbl = prev > 0 ? getCbTxt(g_cbDoc) : L"";
    SendMessageW(g_cbDoc, CB_RESETCONTENT, 0, 0);
    SendMessageW(g_cbDoc, CB_ADDSTRING, 0, (LPARAM)L"Auto - by the patient's problem");
    int restore = 0;
    for (size_t i = 0; i < g_sys.doctors.size(); i++) {
        wstring l = W(ERSystem::docLabel(g_sys.doctors[i]));
        SendMessageW(g_cbDoc, CB_ADDSTRING, 0, (LPARAM)l.c_str());
        if (l == prevLbl) restore = (int)i + 1;
    }
    SendMessageW(g_cbDoc, CB_SETCURSEL, restore, 0);
}
static void refreshDoctors()
{
    int selRow = ListView_GetNextItem(g_lvDoc, -1, LVNI_SELECTED);
    ListView_DeleteAllItems(g_lvDoc);
    g_docIdx.clear();
    wstring f = getCbTxt(g_cbDocFlt);
    for (size_t i = 0; i < g_sys.doctors.size(); i++) {
        const Doctor& d = g_sys.doctors[i];
        if (f.empty() || f == L"All Specialties" || W(d.spec) == f) {
            g_docIdx.push_back((int)i);
            addRow(g_lvDoc, 0, { W(d.id), W(d.name), W(d.spec), W(d.status), W(d.unit),
                                 to_wstring(g_sys.docLoad(ERSystem::docLabel(d))) });
        }
    }
    if (selRow >= 0 && selRow < (int)g_docIdx.size())
        ListView_SetItemState(g_lvDoc, selRow, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
}
static void refreshAll()
{
    if (!g_ready) return;
    // admitted patients
    ListView_DeleteAllItems(g_lvAdmit);
    for (int b = 0; b < 3; b++)
        for (const string& id : g_sys.beds[b]) {
            const Patient& p = g_sys.patients.at(id);
            addRow(g_lvAdmit, p.level, { W(p.name), W(p.id), to_wstring(p.age), levelLbl(p.level),
                                         W(BED_NAMES[b]), W(p.doctor), W(p.reason) });
        }
    // waiting queue
    ListView_DeleteAllItems(g_lvQ);
    vector<const Patient*> waiting = g_sys.waitingSorted();
    int pos = 1;
    string l1Names;
    for (const Patient* p : waiting) {
        addRow(g_lvQ, p->level, { to_wstring(pos++), W(p->name), W(p->id), to_wstring(p->age), levelLbl(p->level),
                                  W(fmtTime(p->arrival, "%H:%M")), W(p->doctor), W(eligibleText(p->level)) });
        if (p->level == 1) l1Names += (l1Names.empty() ? "" : ", ") + p->name;
    }
    // banner
    g_bannerRed = !l1Names.empty();
    g_bannerText = g_bannerRed ? L"ALERT: Level 1 critical patient(s) waiting - no ICU bed: " + W(l1Names)
        : L"STATUS OK: no Level 1 critical patients waiting for ICU.";
    refreshDoctorCombo();
    refreshDoctors();
    // log (append only new lines)
    for (; g_logShown < g_sys.log.size(); g_logShown++) {
        wstring line = W(g_sys.log[g_logShown]) + L"\r\n";
        int len = GetWindowTextLengthW(g_log);
        SendMessageW(g_log, EM_SETSEL, len, len);
        SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)line.c_str());
    }
    SendMessageW(g_log, EM_SCROLLCARET, 0, 0);
    RECT top = { 0, 0, 4000, TOP_H };
    InvalidateRect(g_wnd, &top, FALSE);
}
// ---------- actions ----------
static void clearForm()
{
    for (HWND h : { g_edName, g_edPid, g_edAge, g_edArr, g_edHR, g_edSBP, g_edSpO2, g_edTmp })
        SetWindowTextW(h, L"");
    SendMessageW(g_cbDoc, CB_SETCURSEL, 0, 0);
    updatePreview();
}
static void setStatus(const wstring& s) { SendMessageW(g_sb, SB_SETTEXTW, 0, (LPARAM)s.c_str()); }

static void onAdd()
{
    try {
        string name = getText(g_edName), id = getText(g_edPid);
        if (name.empty() || id.empty()) throw runtime_error("Name and ID are required.");

        double age_d, hr, sbp, spo2, temp;
        if (!parseDouble(getText(g_edAge), age_d) || !parseDouble(getText(g_edHR), hr) ||
            !parseDouble(getText(g_edSBP), sbp) || !parseDouble(getText(g_edSpO2), spo2) ||
            !parseDouble(getText(g_edTmp), temp))
            throw runtime_error("Age and vital signs must be valid numbers.");
        int age = (int)age_d;
        if (age_d != age || age < 0 || age > 120) throw runtime_error("Age must be a whole number between 0 and 120.");
        if (hr < 20 || hr > 300)     throw runtime_error("Heart rate must be between 20 and 300.");
        if (sbp < 40 || sbp > 300)   throw runtime_error("Systolic BP must be between 40 and 300.");
        if (spo2 < 50 || spo2 > 100) throw runtime_error("SpO2 must be between 50 and 100.");
        if (temp < 30 || temp > 45)  throw runtime_error("Temperature must be between 30 and 45.");
        time_t arrival;
        string arr = getText(g_edArr);
        if (arr.empty()) {
            arrival = time(nullptr);
        }
        else {
            int h, m;
            if (sscanf(arr.c_str(), "%d:%d", &h, &m) != 2 || h < 0 || h > 23 || m < 0 || m > 59)
                throw runtime_error("Arrival time must be HH:MM (e.g. 14:30).");
            arrival = todayAt(h, m);
        }
        int dsel = (int)SendMessageW(g_cbDoc, CB_GETCURSEL, 0, 0);
        string docChoice = (dsel > 0 && dsel <= (int)g_sys.doctors.size()) ? ERSystem::docLabel(g_sys.doctors[dsel - 1]) : "";
        vector<string> warnings;
        g_sys.addPatient(name, id, age, arrival, hr, sbp, spo2, temp, docChoice, warnings);
        const Patient& q = g_sys.patients.at(id);
        clearForm();
        refreshAll();
        setStatus(L"Registered " + W(name) + L" (ID " + W(id) + L") - " + levelLbl(q.level) + L" - " +
            (q.status == ADMITTED ? L"admitted to " + W(BED_NAMES[q.bed]) : wstring(L"waiting in queue")) +
            L" - Dr: " + W(q.doctor));
        for (const string& w : warnings)
            MessageBoxW(g_wnd, W(w).c_str(), L"Level 1 patient not placed", MB_ICONWARNING | MB_OK);
    }
    catch (const exception& e) {
        MessageBoxW(g_wnd, W(e.what()).c_str(), L"Invalid input", MB_ICONERROR | MB_OK);
        refreshAll();      // in case something was already changed before the error
    }
}
static void onDischarge(bool confirm)
{
    int sel = ListView_GetNextItem(g_lvAdmit, -1, LVNI_SELECTED);
    if (sel < 0) {
        MessageBoxW(g_wnd, L"Select an admitted patient first.", L"Discharge", MB_ICONINFORMATION | MB_OK);
        return;
    }
    wchar_t nm[128] = {}, idb[128] = {};
    ListView_GetItemText(g_lvAdmit, sel, 0, nm, 128);
    ListView_GetItemText(g_lvAdmit, sel, 1, idb, 128);
    if (confirm) {
        wstring q = L"Discharge " + wstring(nm) + L" (ID " + idb + L")?";
        if (MessageBoxW(g_wnd, q.c_str(), L"Discharge", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    }
    try {
        g_sys.discharge(U(idb));
        refreshAll();
        setStatus(L"Discharged " + wstring(nm) + L" (ID " + idb + L")");
    }
    catch (const exception& e) {
        MessageBoxW(g_wnd, W(e.what()).c_str(), L"Discharge", MB_ICONERROR | MB_OK);
    }
}
static void onDemo()
{
    struct D { const char* n; const char* id; int age; int hh, mm; double hr, sbp, spo2, temp; } demo[] = {
        { "Ahmed",   "D01", 55, 8,  0, 135,  85, 88, 38.5 },   // L1
        { "Mona",    "D02", 34, 8,  5, 120,  95, 93, 39.5 },   // L2
        { "Omar",    "D03", 62, 8, 10, 118,  98, 92, 38.0 },   // L2
        { "Sara",    "D04", 41, 8, 15, 115,  97, 93, 37.0 },   // L2
        { "Khaled",  "D05", 29, 8, 20, 112,  92, 91, 38.0 },   // L2 (limit reached -> Ward)
        { "Laila",   "D06", 70, 8, 25, 105, 120, 95, 38.5 },   // L3
        { "Youssef", "D07", 23, 8, 30,  95, 125, 97, 37.0 },   // L4
        { "Nour",    "D08", 30, 8, 35,  75, 120, 99, 36.8 },   // L5
    };
    int added = 0;
    for (const D& d : demo) {
        try {
            vector<string> w;
            g_sys.addPatient(d.n, d.id, d.age, todayAt(d.hh, d.mm), d.hr, d.sbp, d.spo2, d.temp, "", w);
            added++;
        }
        catch (const exception&) { /* this demo patient is still active (waiting / admitted) */ }
    }
    refreshAll();
    if (added == 0)
        MessageBoxW(g_wnd, L"The demo patients (D01 - D08) are still active.\n\nDischarge them first, then load the demo again.",
            L"Demo Data", MB_ICONINFORMATION | MB_OK);
    else
        setStatus(L"Loaded " + to_wstring(added) + L" demo patient(s)");
}
static void onAddDoc()
{
    string nm = getText(g_edDocNm);
    if (nm.empty()) {
        MessageBoxW(g_wnd, L"Enter the doctor's name first.", L"Add Doctor", MB_ICONINFORMATION | MB_OK);
        return;
    }
    Doctor d;
    d.id = "DOC-" + pad2((int)g_sys.doctors.size() + 1);
    d.name = nm;
    d.spec = U(getCbTxt(g_cbDocSp));
    d.status = "Available";
    d.unit = "Hospital Duty";
    g_sys.doctors.push_back(d);
    SetWindowTextW(g_edDocNm, L"");
    refreshAll();
}
static void onToggleDoc()
{
    int i = ListView_GetNextItem(g_lvDoc, -1, LVNI_SELECTED);
    if (i < 0 || i >= (int)g_docIdx.size()) {
        MessageBoxW(g_wnd, L"Select a doctor first.", L"Doctors", MB_ICONINFORMATION | MB_OK);
        return;}
    string& s = g_sys.doctors[g_docIdx[i]].status;
    s = (s == "Available") ? "Busy" : (s == "Busy" ? "On-Call" : "Available");
    refreshAll();
}
// ---------- window procedures ----------
static LRESULT CALLBACK PanelProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_ERASEBKGND) { RECT r; GetClientRect(hw, &r); FillRect((HDC)wp, &r, g_brBg); return 1; }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hw, &ps);
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(148, 163, 184));
        HGDIOBJ op = SelectObject(dc, pen), obr = SelectObject(dc, GetStockObject(NULL_BRUSH));
        SetBkMode(dc, OPAQUE);
        SetBkColor(dc, CLR_BG);
        for (size_t i = 0; i < g_frames.size(); i++) {
            const Frame& f = g_frames[i];
            if (g_pan[f.panel] != hw) continue;
            RoundRect(dc, f.r.left, f.r.top + 9, f.r.right, f.r.bottom, 6, 6);
            HGDIOBJ of = SelectObject(dc, g_fBold);
            SetTextColor(dc, CLR_TEXT_DARK);
            wstring t = wstring(L" ") + f.title + L" ";
            TextOutW(dc, f.r.left + 10, f.r.top, t.c_str(), (int)t.size());
            SelectObject(dc, of); }
        SelectObject(dc, op); SelectObject(dc, obr);
        DeleteObject(pen);
        EndPaint(hw, &ps);
        return 0;
    }
    if (msg == WM_CTLCOLORSTATIC) {
        HDC dc = (HDC)wp;
        HWND c = (HWND)lp;
        if (c == g_lblBadge) {
            SetBkColor(dc, triageBg(g_prevLvl)); SetTextColor(dc, triageFg(g_prevLvl));
            return (LRESULT)g_brTr[g_prevLvl];
        }
        if (c == g_log) {                           // a read-only EDIT reports itself as STATIC
            SetTextColor(dc, CLR_LOG_FG); SetBkColor(dc, CLR_LOG_BG);
            return (LRESULT)g_brLogBg;
        }
        int id = GetDlgCtrlID(c);
        SetBkMode(dc, TRANSPARENT);
        bool muted = (id == ID_NOTE || id == ID_ELIG || id == ID_DSUG || id == ID_ROUTE);
        SetTextColor(dc, muted ? CLR_TEXT_MUTED : CLR_TEXT_DARK);
        return (LRESULT)g_brBg;
    }
    if (msg == WM_COMMAND || msg == WM_NOTIFY || msg == WM_DRAWITEM) return SendMessageW(g_wnd, msg, wp, lp);
    return DefWindowProcW(hw, msg, wp, lp);
}
static LRESULT CALLBACK MainProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        g_wnd = hw;
        auto mkF = [](int sz, int w, const wchar_t* face) {
            return CreateFontW(sz, 0, 0, 0, w, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
            };
        g_fNorm = mkF(15, FW_NORMAL, L"Segoe UI");  g_fBold = mkF(15, FW_SEMIBOLD, L"Segoe UI");
        g_fTitle = mkF(20, FW_BOLD, L"Segoe UI");   g_fSub = mkF(13, FW_NORMAL, L"Segoe UI");
        g_fKpi = mkF(21, FW_BOLD, L"Segoe UI");     g_fSm = mkF(13, FW_NORMAL, L"Segoe UI");
        g_fMono = mkF(14, FW_NORMAL, L"Consolas");
        g_fVerse = CreateFontW(-34, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Arabic Typesetting");
        g_brBg = CreateSolidBrush(CLR_BG);
        g_brLogBg = CreateSolidBrush(CLR_LOG_BG);
        for (int i = 0; i <= 5; i++) g_brTr[i] = CreateSolidBrush(triageBg(i));
        g_btnDemo = mk(L"BUTTON", L"Load Demo Patients", BS_OWNERDRAW | WS_TABSTOP, 0, 1100, 12, 180, 32, hw, IDC_DEMO, g_fBold);
        g_tab = CreateWindowExW(WS_EX_CONTROLPARENT, WC_TABCONTROLW, L"",
            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_TABSTOP,
            12, TAB_Y, 1240, 540, hw, (HMENU)IDC_TAB, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(g_tab, WM_SETFONT, (WPARAM)g_fBold, TRUE);
        const wchar_t* titles[] = { L" 1. ER Triage && Bed Allocation ", L" 2. Event Log ", L" 3. Doctors && Specialties " };
        for (int i = 0; i < 3; i++) {
            TCITEMW ti = {}; ti.mask = TCIF_TEXT; ti.pszText = const_cast<wchar_t*>(titles[i]);
            SendMessageW(g_tab, TCM_INSERTITEMW, i, (LPARAM)&ti);
            g_pan[i] = CreateWindowExW(WS_EX_CONTROLPARENT, L"ER_Panel", L"",
                WS_CHILD | WS_CLIPCHILDREN | (i == 0 ? WS_VISIBLE : 0),
                0, 0, 1200, 500, g_tab, nullptr, GetModuleHandleW(nullptr), nullptr);
        }
        buildTabs();
        g_sb = CreateWindowExW(0, STATUSCLASSNAMEW, L"System online - ready.", WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
            0, 0, 0, 0, hw, (HMENU)IDC_STATUS, GetModuleHandleW(nullptr), nullptr);
        if (ENABLE_TRANSFER_PROMPT) g_sys.confirmTransfer = askUserTransfer;
        SetTimer(hw, IDT_CLK, 1000, nullptr);
        g_ready = true;
        RECT rc; GetClientRect(hw, &rc);
        layoutUI(rc.right, rc.bottom);
        updatePreview();
        refreshAll();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO* m = (MINMAXINFO*)lp;
        m->ptMinTrackSize.x = 1100; m->ptMinTrackSize.y = 700;
        return 0;
    }
    case WM_SIZE:
        layoutUI(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_TIMER:
        if (wp == IDT_CLK) {                 // live clock
            RECT r = { 0, 0, 4000, HDR_H };
            InvalidateRect(hw, &r, FALSE);
        }
        return 0;
    case WM_ERASEBKGND: { RECT r; GetClientRect(hw, &r); FillRect((HDC)wp, &r, g_brBg); return 1; }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hw, &ps);
        paintTopArea(hw, dc);
        EndPaint(hw, &ps);
        return 0;
    }
    case WM_DRAWITEM:
        drawStyledButton((LPDRAWITEMSTRUCT)lp);
        return TRUE;
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (code == EN_CHANGE && (id == ID_HR || id == ID_SBP || id == ID_SPO2 || id == ID_TEMP)) {
            updatePreview();
        }
        else if (code == CBN_SELCHANGE && id == ID_DOC_FLT) {
            refreshDoctors();
        }
        else if (id == IDOK) {              // Enter key on the registration tab = Add Patient
            if (TabCtrl_GetCurSel(g_tab) == 0) onAdd();
        }
        else if (code == BN_CLICKED) {
            switch (id) {
            case ID_ADD:       onAdd();            break;
            case ID_CLEAR:     clearForm();        break;
            case IDC_DEMO:     onDemo();           break;
            case ID_DISCHARGE: onDischarge(false); break;
            case ID_ADD_DOC:   onAddDoc();         break;
            case ID_TOG_DOC:   onToggleDoc();      break;
            }
        }
        return 0;
    }
    case WM_NOTIFY: {
        NMHDR* h = (NMHDR*)lp;
        if (h->idFrom == IDC_TAB && h->code == TCN_SELCHANGE) {
            int s = TabCtrl_GetCurSel(g_tab);
            for (int i = 0; i < 3; i++) ShowWindow(g_pan[i], i == s ? SW_SHOW : SW_HIDE);
        }
        else if (h->idFrom == ID_LV_ADMIT && h->code == NM_DBLCLK) {
            onDischarge(true);
        }
        else if (h->code == NM_CUSTOMDRAW &&
            (h->hwndFrom == g_lvAdmit || h->hwndFrom == g_lvQ || h->hwndFrom == g_lvDoc)) {
            return customDrawLV((LPNMLVCUSTOMDRAW)lp);
        }
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hw, IDT_CLK);
        for (HFONT f : { g_fNorm, g_fBold, g_fTitle, g_fSub, g_fKpi, g_fSm, g_fMono, g_fVerse }) DeleteObject(f);
        DeleteObject(g_brBg); DeleteObject(g_brLogBg);
        for (int i = 0; i <= 5; i++) DeleteObject(g_brTr[i]);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}
int WINAPI WinMain(HINSTANCE hi, HINSTANCE, LPSTR, int show)
{
    INITCOMMONCONTROLSEX ic = { sizeof(ic), ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&ic);
    WNDCLASSEXW wp = {};
    wp.cbSize = sizeof(wp); wp.lpfnWndProc = PanelProc; wp.hInstance = hi;
    wp.hCursor = LoadCursor(NULL, IDC_ARROW); wp.lpszClassName = L"ER_Panel";
    RegisterClassExW(&wp);
    WNDCLASSEXW wm = {};
    wm.cbSize = sizeof(wm); wm.lpfnWndProc = MainProc; wm.hInstance = hi;
    wm.hCursor = LoadCursor(NULL, IDC_ARROW); wm.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wm.lpszClassName = L"ER_Main";
    RegisterClassExW(&wm);
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int ww = min(1320, sw - 40), wh = min(780, sh - 60);
    HWND hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, L"ER_Main", W(APP_TITLE).c_str(),
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        (sw - ww) / 2, (sh - wh) / 2, ww, wh, NULL, NULL, hi, NULL);
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return (int)msg.wParam;
}
#endif // ER_LOGIC_ONLY
