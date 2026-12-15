#include "ap_menu.h"

#include "ap_client.h"
#include "ap_texture.h"
#include "engine_call.h"
#include "game_alloc.h"
#include "game_build.h"
#include "log.h"
#include "ue3.h"
#include "ui_fix.h"

#include "MinHook.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace bsap::apmenu {

namespace {

using namespace bsap::build;

struct FString {
    wchar_t* data;
    std::int32_t num;
    std::int32_t max;
};

// __thiscall modeled as __fastcall with a dummy edx.
using Localize_t = FString*(__cdecl*)(FString* out, const wchar_t* section, const wchar_t* key, const wchar_t* package,
                                      const wchar_t* lang, int optional);
using NoArg_t = void(__fastcall*)(void* self, void* edx);
using FollowLink_t = void(__fastcall*)(void* self, void* edx, int link, int a, int b);
using GoBack_t = void(__fastcall*)(void* self, void* edx, int sound);
using FindWidget_t = void*(__fastcall*)(void* self, void* edx, const void* name);
using CloseModal_t = void(__fastcall*)(void* self, void* edx, int* modalId);
using SelectedIndex_t = int(__fastcall*)(void* list, void* edx);
using GetString_t = FString*(__fastcall*)(void* gfx, void* edx, FString* out, const char* member);
using SetString_t = void(__fastcall*)(void* gfx, void* edx, const char* member, const FString* value);
using ShowError_t = void(__fastcall*)(void* self, void* edx, int code);
using WaitCallback_t = void(__fastcall*)(void* self, void* edx, int modalId, int result, int index);
using SetVisible_t = void(__fastcall*)(void* gfx, void* edx, int visible);
using GetObject_t = void*(__fastcall*)(void* gfx, void* edx, const char* member, const void* type);
using UtilityClicked_t = void(__fastcall*)(void* self, void* edx, UtilityClickArgs args);
using GetVariableObject_t = void*(__fastcall*)(void* movie, void* edx, const char* path, const void* type);

// Scaleform's GFxValue (32 bits): a GFxObject holds one at +0x28.
struct GfxValue {
    void* iface;
    std::uint32_t type;  // 0 undefined, 1 null, 2 bool, 3 number, 4 string, 6 object, 7 array, 8 clip
    const void* data;
};
static_assert(sizeof(GfxValue) == 12, "GFxValue layout");
constexpr std::size_t kGfxObjectValue = 0x28;
constexpr std::uint32_t kGfxTypeMask = 0x8F, kGfxManaged = 0x40, kGfxString = 4, kGfxClip = 8;
using GfxInvoke_t = bool(__fastcall*)(void* iface, void* edx, const void* data, GfxValue* result, const char* method,
                                      const GfxValue* args, std::size_t count, bool isClip);
using GfxRelease_t = void(__fastcall*)(void* iface, void* edx, GfxValue* value, const void* data);

std::uintptr_t Base() {
    static const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleA("BioShockInfinite.exe"));
    return base;
}

template <typename T>
T Fn(std::uintptr_t rva) {
    return reinterpret_cast<T>(Base() + rva);
}

const void* Name(std::uintptr_t rva) {
    return reinterpret_cast<const void*>(Base() + rva);
}

Localize_t g_localize = nullptr;
NoArg_t g_accountAccept = nullptr;
NoArg_t g_accountActivate = nullptr;
GoBack_t g_goBack = nullptr;
UtilityClicked_t g_utilityClicked = nullptr;
void* g_accountTick = nullptr;  // never called
NoArg_t g_formAccept = nullptr;
WaitCallback_t g_formWaitCallback = nullptr;
using Tick_t = void(__fastcall*)(void* self, void* edx, float deltaTime);
Tick_t g_formTick = nullptr;
WaitCallback_t g_waitCallback = nullptr;

void* GMalloc() {
    return *reinterpret_cast<void**>(Base() + Current().rvaGMalloc);
}

void* GameMalloc(std::size_t bytes) {
    void* gm = GMalloc();
    if (!gm) return nullptr;
    using Malloc_t = void*(__fastcall*)(void* self, void* edx, DWORD count, DWORD alignment);
    void* const* vtable = *static_cast<void* const* const*>(gm);
    return reinterpret_cast<Malloc_t>(vtable[kMallocSlotMalloc / 4])(gm, nullptr, static_cast<DWORD>(bytes), 8);
}

void GameFree(void* p) {
    void* gm = GMalloc();
    if (!gm || !p) return;
    using Free_t = void(__fastcall*)(void* self, void* edx, void* ptr);
    void* const* vtable = *static_cast<void* const* const*>(gm);
    reinterpret_cast<Free_t>(vtable[kMallocSlotFree / 4])(gm, nullptr, p);
}

std::wstring TakeString(FString& s) {
    std::wstring text = s.data && s.num > 0 ? std::wstring(s.data) : std::wstring();
    GameFree(s.data);
    s = {};
    return text;
}

std::string Utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring Wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

enum Msg {
    kAddressLabel,
    kDisconnectButton,
    kConnected,
    kDisconnected,
    kNotConnected,
    kBadAddress,
    kUnreachable,
    kInvalidSlot,
    kInvalidGame,
    kInvalidPassword,
    kIncompatibleVersion,
    kRefused,
    kStatusConnected,
    kStatusIdle,
    kStatusRetry,
    kAutoConnect,    // button hint, after a check box
    kConnectButton,  // Legacy login screen
    kPasswordLabel,
    kMsgCount
};

// %1 = server:port, %2 = player name, %3 = refusal detail.
struct Language {
    const char* code;
    const wchar_t* text[kMsgCount];
};

const Language kLanguages[] = {
    {"INT",
     {L"SLOT@SERVER:PORT", L"DISCONNECT", L"Connected to %1 as %2.", L"Disconnected from Archipelago.",
      L"You are not connected to Archipelago.",
      L"Enter your slot name, the server and its port as name@server:port, for example Booker@archipelago.gg:38281.",
      L"Could not reach %1. Check the address and port, and that the server is running.",
      L"There is no player named \"%2\" in this game.", L"The slot \"%2\" is not a BioShock Infinite slot.",
      L"Wrong password.", L"This server needs a newer version of the mod.", L"The server refused the connection (%3).",
      L"CONNECTED: %2", L"NOT CONNECTED", L"RECONNECTING...", L"AUTO-CONNECT", L"CONNECT", L"PASSWORD"}},
    {"FRA",
     {L"NOM@SERVEUR:PORT", L"DÉCONNEXION", L"Connecté à %1 en tant que %2.", L"Déconnecté d'Archipelago.",
      L"Tu n'es pas connecté à Archipelago.",
      L"Saisis ton nom de joueur, le serveur et son port sous la forme nom@serveur:port, par exemple "
      L"Booker@archipelago.gg:38281.",
      L"Impossible de joindre %1. Vérifie l'adresse et le port, et que le serveur est lancé.",
      L"Aucun joueur nommé « %2 » dans cette partie.", L"Le joueur « %2 » n'est pas un slot BioShock Infinite.",
      L"Mot de passe incorrect.", L"Ce serveur demande une version plus récente du mod.",
      L"Le serveur a refusé la connexion (%3).", L"CONNECTÉ : %2", L"NON CONNECTÉ", L"RECONNEXION...",
      L"CONNEXION AUTO", L"CONNEXION", L"MOT DE PASSE"}},
    {"DEU",
     {L"NAME@SERVER:PORT", L"TRENNEN", L"Verbunden mit %1 als %2.", L"Von Archipelago getrennt.",
      L"Du bist nicht mit Archipelago verbunden.",
      L"Gib deinen Spielernamen, den Server und den Port im Format name@server:port ein, zum Beispiel "
      L"Booker@archipelago.gg:38281.",
      L"%1 ist nicht erreichbar. Prüfe Adresse und Port und ob der Server läuft.",
      L"In diesem Spiel gibt es keinen Spieler namens \"%2\".", L"Der Slot \"%2\" ist kein BioShock-Infinite-Slot.",
      L"Falsches Passwort.", L"Dieser Server benötigt eine neuere Version des Mods.",
      L"Der Server hat die Verbindung abgelehnt (%3).", L"VERBUNDEN: %2", L"NICHT VERBUNDEN", L"VERBINDE...",
      L"AUTOM. VERBINDEN", L"VERBINDEN", L"PASSWORT"}},
    {"ITA",
     {L"NOME@SERVER:PORTA", L"DISCONNETTI", L"Connesso a %1 come %2.", L"Disconnesso da Archipelago.",
      L"Non sei connesso ad Archipelago.",
      L"Inserisci il nome del giocatore, il server e la porta nel formato nome@server:porta, ad esempio "
      L"Booker@archipelago.gg:38281.",
      L"Impossibile raggiungere %1. Controlla indirizzo e porta, e che il server sia avviato.",
      L"Nessun giocatore di nome \"%2\" in questa partita.", L"Lo slot \"%2\" non è uno slot di BioShock Infinite.",
      L"Password errata.", L"Questo server richiede una versione più recente della mod.",
      L"Il server ha rifiutato la connessione (%3).", L"CONNESSO: %2", L"NON CONNESSO", L"RICONNESSIONE...",
      L"CONNESSIONE AUTO", L"CONNETTI", L"PASSWORD"}},
    {"ESN",
     {L"NOMBRE@SERVIDOR:PUERTO", L"DESCONECTAR", L"Conectado a %1 como %2.", L"Desconectado de Archipelago.",
      L"No estás conectado a Archipelago.",
      L"Introduce tu nombre de jugador, el servidor y su puerto con el formato nombre@servidor:puerto, por ejemplo "
      L"Booker@archipelago.gg:38281.",
      L"No se puede conectar con %1. Comprueba la dirección y el puerto, y que el servidor esté en marcha.",
      L"No hay ningún jugador llamado \"%2\" en esta partida.", L"El slot \"%2\" no es de BioShock Infinite.",
      L"Contraseña incorrecta.", L"Este servidor necesita una versión más reciente del mod.",
      L"El servidor ha rechazado la conexión (%3).", L"CONECTADO: %2", L"NO CONECTADO", L"RECONECTANDO...",
      L"CONEXIÓN AUTO", L"CONECTAR", L"CONTRASEÑA"}},
};

const Language* g_language = nullptr;

// Game language: the one whose UserInterface file gives the same "PASSWORD" as the game.
void DetectLanguage() {
    const Localize_t localize = g_localize ? g_localize : Fn<Localize_t>(Current().rvaLocalize);
    FString value{};
    localize(&value, L"DNAGeneral", L"FORM_PASSWORD", L"UserInterface", nullptr, 0);
    std::string code = uifix::LanguageWithValue("UserInterface", L"[DNAGeneral]", L"FORM_PASSWORD", TakeString(value));
    if (code == "ESM") code = "ESN";
    g_language = &kLanguages[0];
    for (const Language& l : kLanguages) {
        if (code == l.code) g_language = &l;
    }
    Log("apmenu: game language %s, texts %s", code.empty() ? "?" : code.c_str(), g_language->code);
}

std::wstring Text(Msg msg) {
    const apclient::Address& a = apclient::CurrentAddress();
    std::wstring s = g_language->text[msg];
    for (const auto& [key, value] : {std::pair<const wchar_t*, std::wstring>{L"%1", Wide(a.HostPort())},
                                     {L"%2", Wide(a.name)},
                                     {L"%3", Wide(apclient::FailureDetail())}}) {
        for (std::size_t i; (i = s.find(key)) != std::wstring::npos;) s.replace(i, 2, value);
    }
    return s;
}

// Replaced translations ("Section/Key" of the UserInterface package). Fixed ones are for the
// screen; temporary ones only live while a modal is built, which is synchronous.

std::mutex g_overrideMutex;
std::map<std::wstring, std::wstring> g_fixed, g_temporary;

FString* __cdecl LocalizeDetour(FString* out, const wchar_t* section, const wchar_t* key, const wchar_t* package,
                                const wchar_t* lang, int optional) {
    if (out && section && key && package && _wcsicmp(package, L"UserInterface") == 0) {
        std::wstring text;
        bool found = false;
        {
            std::lock_guard<std::mutex> lock(g_overrideMutex);
            const std::wstring id = std::wstring(section) + L"/" + key;
            for (const auto* table : {&g_temporary, &g_fixed}) {
                if (const auto it = table->find(id); !found && it != table->end()) {
                    text = it->second;
                    found = true;
                }
            }
        }
        if (found) {
            const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
            if (auto* data = static_cast<wchar_t*>(GameMalloc(bytes))) {
                std::memcpy(data, text.c_str(), bytes);
                *out = {data, static_cast<std::int32_t>(text.size() + 1), static_cast<std::int32_t>(text.size() + 1)};
                return out;
            }
        }
    }
    return g_localize(out, section, key, package, lang, optional);
}

bool MovieOpen(const void* movie) {
    ue3::Property p;
    std::uint32_t bits = 0;
    return ue3::FindProperty(movie, "bMovieIsOpen", &p) &&
           ue3::ReadBytes(static_cast<const std::uint8_t*>(movie) + p.offset, &bits, sizeof(bits)) &&
           (bits & p.boolMask);
}

bool AccountMenuOpen(void* menu) {
    if (!ue3::IsObject(menu) || ue3::ClassName(menu) != "XTwoKAccountMenu") return false;
    ue3::Property p;
    std::uint32_t bits = 0;
    return ue3::FindProperty(menu, "bMovieIsOpen", &p) &&
           ue3::ReadBytes(static_cast<const std::uint8_t*>(menu) + p.offset, &bits, sizeof(bits)) &&
           (bits & p.boolMask);
}

// Legacy login form.
bool IsForm(const void* menu) {
    return ue3::IsObject(menu) && ue3::ClassName(menu) == "XTwoKCreateAccountMenu";
}

// A screen that can show our modal windows.
bool LoginMenuOpen(void* menu) {
    return AccountMenuOpen(menu) || (IsForm(menu) && MovieOpen(menu));
}

void* Widget(void* menu, std::uintptr_t nameRva) {
    return Fn<FindWidget_t>(Current().rvaMenuFindWidget)(menu, nullptr, Name(nameRva));
}

std::wstring ReadField(void* menu, std::uintptr_t nameRva) {
    void* widget = Widget(menu, nameRva);
    if (!widget) return {};
    FString value{};
    Fn<GetString_t>(Current().rvaGFxGetString)(widget, nullptr, &value, "text");
    return TakeString(value);
}

bool WriteField(void* menu, std::uintptr_t nameRva, const std::wstring& text) {
    void* widget = Widget(menu, nameRva);
    if (!widget) return false;
    std::wstring copy = text;
    const FString value{copy.data(), static_cast<std::int32_t>(copy.size() + 1),
                        static_cast<std::int32_t>(copy.size() + 1)};
    Fn<SetString_t>(Current().rvaGFxSetString)(widget, nullptr, "text", &value);
    return true;
}

enum class Modal { Wait, Success, Error, Info };

void ShowFormModal(void* form, Modal kind, const std::wstring& body);

void ShowModal(void* menu, Modal kind, const std::wstring& body = {}) {
    if (IsForm(menu)) {
        ShowFormModal(menu, kind, body);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(g_overrideMutex);
        g_temporary.clear();
        switch (kind) {
            case Modal::Wait:
                g_temporary[L"DNAGeneral/TITLE_2KACCOUNT"] = L"ARCHIPELAGO";
                break;
            case Modal::Success:
                g_temporary[L"XTwoKAccountMenu/SA03_TITLE_1"] = L"ARCHIPELAGO";
                g_temporary[L"XTwoKAccountMenu/SA03_BODY_1"] = body;
                break;
            case Modal::Info:
                g_temporary[L"XTwoKAccountMenu/SA01_TITLE_2_ERROR"] = L"ARCHIPELAGO";
                [[fallthrough]];
            case Modal::Error:  // original title: "CONNECTION ERROR"
                g_temporary[L"XTwoKAccountMenu/SA01_BODY_2"] = body;
                break;
        }
    }
    switch (kind) {
        case Modal::Wait:
            Fn<NoArg_t>(Current().rvaAccountShowWait)(menu, nullptr);
            break;
        case Modal::Success:
            Fn<NoArg_t>(Current().rvaAccountShowSuccess)(menu, nullptr);
            break;
        default:
            Fn<ShowError_t>(Current().rvaAccountShowError)(menu, nullptr, Current().accountErrorBadCredentials);
            break;
    }
    std::lock_guard<std::mutex> lock(g_overrideMutex);
    g_temporary.clear();
}

void* g_pendingMenu = nullptr;
int g_waitModalId = 0;
bool g_waitOpen = false;  // false: closed by us (its callback will be ignored)
// Window to show on the next frame (after the waiting window closes).
struct Queued {
    void* menu = nullptr;
    Modal kind = Modal::Info;
    std::wstring body;
};
Queued g_queued;

int* WaitIdField(void* menu) {
    return reinterpret_cast<int*>(static_cast<std::uint8_t*>(menu) +
                                  (IsForm(menu) ? kFormWaitModalId : kAccountWaitModalId));
}

void CloseWait(void* menu) {
    g_waitOpen = false;
    if (LoginMenuOpen(menu) && *WaitIdField(menu) == g_waitModalId && g_waitModalId) {
        Fn<CloseModal_t>(Current().rvaMenuCloseModal)(menu, nullptr, WaitIdField(menu));
    }
}

Msg FailureMessage(apclient::Failure f) {
    switch (f) {
        case apclient::Failure::InvalidSlot:
            return kInvalidSlot;
        case apclient::Failure::InvalidGame:
            return kInvalidGame;
        case apclient::Failure::InvalidPassword:
            return kInvalidPassword;
        case apclient::Failure::IncompatibleVersion:
            return kIncompatibleVersion;
        case apclient::Failure::Refused:
            return kRefused;
        default:
            return kUnreachable;
    }
}

void ConnectWith(void* menu, const std::wstring& address, const std::wstring& password) {
    apclient::Address a;
    if (!apclient::ParseAddress(Utf8(address), &a)) {
        Log("apmenu: invalid address \"%s\"", Utf8(address).c_str());
        ShowModal(menu, Modal::Error, g_language->text[kBadAddress]);
        return;
    }
    apclient::Connect(a, Utf8(password));
    ShowModal(menu, Modal::Wait);
    g_pendingMenu = menu;
    g_waitModalId = *WaitIdField(menu);
    g_waitOpen = g_waitModalId != 0;
}

void OnConnectPressed(void* menu) {
    ConnectWith(menu, ReadField(menu, Current().rvaNameAccountEmail),
                ReadField(menu, Current().rvaNameAccountPassword));
}

void OnDisconnectPressed(void* menu) {
    if (apclient::GetState() == apclient::State::Idle) {
        ShowModal(menu, Modal::Info, Text(kNotConnected));
        return;
    }
    apclient::Disconnect();
    ShowModal(menu, Modal::Info, Text(kDisconnected));
}

bool BoolProperty(const void* obj, const char* name) {
    ue3::Property p;
    std::uint32_t bits = 0;
    return ue3::FindProperty(obj, name, &p) &&
           ue3::ReadBytes(static_cast<const std::uint8_t*>(obj) + p.offset, &bits, sizeof(bits)) && (bits & p.boolMask);
}

// Y on the main menu: straight to the login screen (XMainMenu vtable).
void __fastcall MainMenuOnYDetour(void* self, void* /*edx*/) {
    if (BoolProperty(self, "bCreditsMoviePlaying") || BoolProperty(self, "bPlayingFirstCredits")) return;
    Fn<FollowLink_t>(Current().rvaMenuFollowLink)(self, nullptr, kMainMenuAccountLink, 1, 1);
}

// Legacy: a click on the main menu's 2K box does the same as Y (kind != 0: no 2K login).
void __fastcall UtilityClickedDetour(void* self, void* edx, UtilityClickArgs args) {
    ue3::Property p;
    if (args.kind == 0 && ue3::FindProperty(self, "FlashCommandTargetScreenOverrideCache", &p)) {
        const void* menu = ue3::ObjectField(self, p);
        if (ue3::IsObject(menu) && ue3::ClassName(menu) == "XMainMenu") {
            MainMenuOnYDetour(const_cast<void*>(menu), nullptr);
            args.kind = 1;
        }
    }
    g_utilityClicked(self, edx, args);
}

// Legacy login screen (below).
void __fastcall AccountTickDetour(void* self, void* edx, float deltaTime);
void __fastcall FormAcceptDetour(void* self, void* edx);
void __fastcall FormWaitCallbackDetour(void* self, void* edx, int modalId, int result, int index);
void __fastcall FormTickDetour(void* self, void* edx, float deltaTime);
void ResetFormOnOpen(void* account);
void HideAccountScreen(void* account);

void __fastcall AccountAcceptDetour(void* self, void* edx) {
    if (Current().rvaAccountTick) return;  // the game's opens the 2K link in the browser
    void* list = Fn<FindWidget_t>(Current().rvaMenuFindList)(self, nullptr, Name(Current().rvaNameAccountList));
    const int row = list ? (Fn<SelectedIndex_t>(Current().rvaListSelectedIndex)(list, nullptr) & 0xFF) : -1;
    if (row == kAccountRowConnect) {
        OnConnectPressed(self);
    } else if (row == kAccountRowCreate) {
        OnDisconnectPressed(self);
    } else {
        g_accountAccept(self, edx);
    }
}

// Closing OUR waiting window: by us (ignored) or by Cancel (we give up). False: not ours.
bool OnWaitClosed(void* self, int modalId) {
    if (!g_waitModalId || modalId != g_waitModalId) return false;
    if (*WaitIdField(self) == modalId) *WaitIdField(self) = 0;
    g_waitModalId = 0;
    if (g_waitOpen) {
        g_waitOpen = false;
        g_pendingMenu = nullptr;
        apclient::Disconnect();
        Log("apmenu: connection cancelled");
    }
    return true;
}

void __fastcall WaitCallbackDetour(void* self, void* edx, int modalId, int result, int index) {
    if (!OnWaitClosed(self, modalId)) g_waitCallback(self, edx, modalId, result, index);
}

bool Hook(std::uintptr_t rva, void* detour, void** original) {
    void* target = reinterpret_cast<void*>(Base() + rva);
    return MH_CreateHook(target, detour, original) == MH_OK && MH_EnableHook(target) == MH_OK;
}

// The account screen's activation sends it back when a 2K account is linked: it is a 2K login
// screen. Ours has nothing to do with 2K, so that GoBack is skipped; the rest of the activation runs.
void* g_activating = nullptr;

void __fastcall AccountActivateDetour(void* self, void* edx) {
    if (Current().rvaAccountTick) ResetFormOnOpen(self);
    g_activating = self;
    g_accountActivate(self, edx);
    g_activating = nullptr;
    if (Current().rvaAccountTick) HideAccountScreen(self);
}

void __fastcall GoBackDetour(void* self, void* edx, int sound) {
    if (self && self == g_activating) {
        Log("apmenu: 2K account linked, the login screen stays open");
        return;
    }
    g_goBack(self, edx, sound);
}

// XMainMenu's Y slot. Only that vtable changes.
bool PatchMainMenuOnY() {
    auto** slot = reinterpret_cast<void**>(Base() + Current().rvaMainMenuVtable) + Current().mainMenuOnYSlot / 4;
    void* const expected = reinterpret_cast<void*>(Base() + Current().rvaMainMenuOnY);
    if (*slot != expected) {
        Log("apmenu: unexpected XMainMenu vtable (%p instead of %p)", *slot, expected);
        return false;
    }
    DWORD protect = 0;
    if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &protect)) return false;
    *slot = reinterpret_cast<void*>(&MainMenuOnYDetour);
    VirtualProtect(slot, sizeof(*slot), protect, &protect);
    return true;
}

bool InstallHooks() {
    const bool ok =
        Hook(Current().rvaLocalize, reinterpret_cast<void*>(&LocalizeDetour), reinterpret_cast<void**>(&g_localize)) &&
        PatchMainMenuOnY() &&
        Hook(Current().rvaAccountAcceptOrSelect, reinterpret_cast<void*>(&AccountAcceptDetour),
             reinterpret_cast<void**>(&g_accountAccept)) &&
        Hook(Current().rvaAccountWaitCallback, reinterpret_cast<void*>(&WaitCallbackDetour),
             reinterpret_cast<void**>(&g_waitCallback)) &&
        Hook(Current().rvaAccountActivate, reinterpret_cast<void*>(&AccountActivateDetour),
             reinterpret_cast<void**>(&g_accountActivate)) &&
        Hook(Current().rvaMenuGoBack, reinterpret_cast<void*>(&GoBackDetour), reinterpret_cast<void**>(&g_goBack)) &&
        (!Current().rvaAccountTick ||
         (Hook(Current().rvaAccountTick, reinterpret_cast<void*>(&AccountTickDetour), &g_accountTick) &&
          Hook(Current().rvaFormAcceptOrSelect, reinterpret_cast<void*>(&FormAcceptDetour),
               reinterpret_cast<void**>(&g_formAccept)) &&
          Hook(Current().rvaFormWaitCallback, reinterpret_cast<void*>(&FormWaitCallbackDetour),
               reinterpret_cast<void**>(&g_formWaitCallback)) &&
          Hook(Current().rvaFormTick, reinterpret_cast<void*>(&FormTickDetour),
               reinterpret_cast<void**>(&g_formTick)))) &&
        (!Current().rvaUtilityTwoKClicked ||
         Hook(Current().rvaUtilityTwoKClicked, reinterpret_cast<void*>(&UtilityClickedDetour),
              reinterpret_cast<void**>(&g_utilityClicked)));
    Log(ok ? "apmenu: Archipelago login screen in place" : "apmenu: ERROR, cannot hook the menus");
    return ok;
}

// Element of XSequentialMenu.ButtonHintEntries. CommandName is shown as is (it is localized when
// the menu is loaded, not when drawn).
struct HintEntry {
    alloc::FStringHeader commandName;
    std::int32_t inputAlias[2];  // FName
    std::int32_t additionalInputAlias[2];
    std::uint32_t flags;  // 1 bUseCommandNameInsteadOfAliasLocalizedName, 2 bDisableMouseClickable
    alloc::FStringHeader textToAppend;
};
static_assert(sizeof(HintEntry) == 0x2C, "layout of a button hint entry");

constexpr wchar_t kButtonLabel[] = L"ARCHIPELAGO";

// "2K ACCOUNT" / "LOG IN" / "UNLINK 2K ACCOUNT" -> ARCHIPELAGO (Y button).
void RelabelHints(const void* context) {
    static const void* cls = nullptr;
    if (!ue3::IsObject(cls)) cls = ue3::FindClass("XMenuLevelUtilityScreen");
    const std::wstring label = kButtonLabel;
    ue3::ForEachObjectOfClass(cls, [&](int, const void* screen) {
        if (ue3::ObjectName(screen).rfind("Default__", 0) == 0) return;
        for (const char* prop :
             {"TwoKLoginButtonHintEntries", "TwoKLinkButtonHintEntries", "TwoKUnlinkButtonHintEntries"}) {
            ue3::Property p;
            ue3::ArrayHeader entries{};
            HintEntry first{};
            if (!ue3::FindProperty(screen, prop, &p) ||
                !ue3::ReadBytes(static_cast<const std::uint8_t*>(screen) + p.offset, &entries, sizeof(entries)) ||
                entries.num < 1 || !ue3::ReadBytes(entries.data, &first, sizeof(first))) {
                continue;
            }
            const alloc::FStringHeader& current = first.commandName;
            std::wstring text(static_cast<std::size_t>(current.num > 0 && current.num < 64 ? current.num : 0), L'\0');
            if (!text.empty()) ue3::ReadBytes(current.data, text.data(), text.size() * sizeof(wchar_t));
            if (text.c_str() == label) continue;
            alloc::FStringHeader fresh{};
            if (alloc::NewString(context, label, &fresh)) ue3::WriteBytes(entries.data, &fresh, sizeof(fresh));
        }
    });
}

std::set<void*> g_openMenus;

std::wstring GfxString(void* gfx, const char* member) {
    FString value{};
    Fn<GetString_t>(Current().rvaGFxGetString)(gfx, nullptr, &value, member);
    return TakeString(value);
}

double GfxNumber(void* gfx, const char* member) {
    return std::wcstod(GfxString(gfx, member).c_str(), nullptr);
}

// Legacy: centers the state text and the hint below it in the 2K box.
void AlignMenuBadge(const void* screen, void* widget, void* label) {
    ue3::Property hintsProp;
    if (!ue3::FindProperty(screen, "TwoKButtonHints", &hintsProp)) return;
    void* hints = const_cast<void*>(ue3::ObjectField(screen, hintsProp));
    if (!ue3::IsObject(hints)) return;
    if (GfxString(label, "autoSize") != L"center") {
        std::wstring center = L"center";
        const FString value{center.data(), static_cast<std::int32_t>(center.size() + 1),
                            static_cast<std::int32_t>(center.size() + 1)};
        Fn<SetString_t>(Current().rvaGFxSetString)(label, nullptr, "autoSize", &value);
    }
    const double axis = GfxNumber(widget, "_x") + GfxNumber(label, "_x") + GfxNumber(label, "_width") / 2;
    if (std::abs(GfxNumber(hints, "_x") - axis) < 0.5) return;
    std::wstring x = std::to_wstring(axis);
    const FString value{x.data(), static_cast<std::int32_t>(x.size() + 1), static_cast<std::int32_t>(x.size() + 1)};
    Fn<SetString_t>(Current().rvaGFxSetString)(hints, nullptr, "_x", &value);
}

// The main menu's 2K box: logos hidden, Archipelago state instead of "NOT LINKED". Reapplied
// regularly since the game updates it.
void UpdateMenuBadge() {
    static const void* cls = nullptr;
    if (!ue3::IsObject(cls)) cls = ue3::FindClass("XMenuLevelUtilityScreen");
    const apclient::State state = apclient::GetState();
    const std::wstring status = Text(state == apclient::State::Connected ? kStatusConnected
                                     : state == apclient::State::Idle    ? kStatusIdle
                                                                         : kStatusRetry);
    const void* gfxClass = *reinterpret_cast<const void* const*>(Base() + Current().rvaGFxObjectClass);
    ue3::ForEachObjectOfClass(cls, [&](int, const void* screen) {
        if (ue3::PathName(screen).rfind("Transient.", 0) != 0 || !MovieOpen(screen)) return;
        const auto field = [&](std::size_t offset) {
            void* obj = nullptr;
            ue3::ReadBytes(static_cast<const std::uint8_t*>(screen) + offset, &obj, sizeof(obj));
            return ue3::IsObject(obj) && ue3::ClassName(obj) == "GFxObject" ? obj : nullptr;
        };
        for (const std::size_t offset :
             {Current().utilityTwoKLoading, Current().utilityTwoKLogo, Current().utilityTwoKLogoOffline}) {
            if (void* logo = field(offset)) Fn<SetVisible_t>(Current().rvaGFxSetVisible)(logo, nullptr, 0);
        }
        void* widget = field(Current().utilityTwoKWidget);
        void* label = widget && gfxClass
                          ? Fn<GetObject_t>(Current().rvaGFxGetObject)(widget, nullptr, "textField", gfxClass)
                          : nullptr;
        if (ue3::IsObject(label)) {
            std::wstring copy = status;
            const FString value{copy.data(), static_cast<std::int32_t>(copy.size() + 1),
                                static_cast<std::int32_t>(copy.size() + 1)};
            Fn<SetString_t>(Current().rvaGFxSetString)(label, nullptr, "text", &value);
            if (Current().utilityShowHint) AlignMenuBadge(screen, widget, label);
        }
    });
}

void* OpenForm();
void PasteInForm(void* form, int row, const std::wstring& text);

void PrefillOpenMenus() {
    static std::set<void*> filled;
    static const void* cls = nullptr;
    if (!ue3::IsObject(cls)) cls = ue3::FindClass("XTwoKAccountMenu");
    std::set<void*> open;
    ue3::ForEachObjectOfClass(cls, [&](int, const void* obj) {
        void* menu = const_cast<void*>(obj);
        if (AccountMenuOpen(menu)) open.insert(menu);
    });
    if (void* form = OpenForm()) open.insert(form);
    g_openMenus = open;
    if (Current().rvaAccountTick) return;  // Legacy: LayOutForm fills the fields
    for (auto it = filled.begin(); it != filled.end();) {
        it = open.count(*it) ? std::next(it) : filled.erase(it);
    }
    std::string address, password;
    apclient::Saved(&address, &password);
    for (void* menu : open) {
        if (filled.count(menu)) continue;
        if (address.empty() || (WriteField(menu, Current().rvaNameAccountEmail, Wide(address)) &&
                                WriteField(menu, Current().rvaNameAccountPassword, Wide(password)))) {
            filled.insert(menu);
        }
    }
}

// Auto-connect: the screen has no check box widget, so a third button hint ("[X] AUTO-CONNECT", Y
// or click) follows SELECT and BACK. The game draws it with the right key for keyboard or
// controller.

bool g_autoConnect = true;
bool g_hintChanged = false;  // toggled: update the hint on the next frame

std::wstring AutoConnectLabel() {
    return std::wstring(g_autoConnect ? L"[X] " : L"[  ] ") + g_language->text[kAutoConnect];
}

std::int32_t YButtonAlias() {
    static const std::int32_t alias = ue3::FindName("UI Generic Y/Triangle Button");
    return alias;
}

void RefreshHints(void* menu) {
    if (const void* update = ue3::FindFunction(menu, "OnButtonHintUpdateRequired")) {
        std::uint8_t noParms[16] = {};
        engine::CallRaw(menu, update, noParms);
    }
}

void UpdateAutoConnectHint(const void* context, void* menu) {
    ue3::Property p;
    if (YButtonAlias() < 0 || !ue3::FindProperty(menu, "ButtonHintEntries", &p)) return;
    void* arrayAt = static_cast<std::uint8_t*>(menu) + p.offset;
    ue3::ArrayHeader h{};
    if (!ue3::ReadBytes(arrayAt, &h, sizeof(h)) || h.num < 1 || h.num > 8 || h.num > h.max) return;
    std::vector<HintEntry> entries(static_cast<std::size_t>(h.num));
    if (!ue3::ReadBytes(h.data, entries.data(), entries.size() * sizeof(HintEntry))) return;
    // The layout is checked on the game's own first hint (SELECT) before writing anything.
    if (ue3::NameString(entries[0].inputAlias[0]) != "UI Accept / Select") {
        static bool logged = false;
        if (!logged) Log("apmenu: unexpected button hint layout, no auto-connect hint");
        logged = true;
        return;
    }
    const std::wstring label = AutoConnectLabel();
    alloc::FStringHeader text{};
    for (int i = 0; i < h.num; ++i) {
        HintEntry& e = entries[static_cast<std::size_t>(i)];
        if (e.inputAlias[0] != YButtonAlias()) continue;
        std::wstring current(static_cast<std::size_t>(e.commandName.num > 0 ? e.commandName.num - 1 : 0), L'\0');
        if (!current.empty()) ue3::ReadBytes(e.commandName.data, current.data(), current.size() * sizeof(wchar_t));
        if (current == label || !alloc::NewString(context, label, &text)) return;
        GameFree(e.commandName.data);
        ue3::WriteBytes(h.data + i * sizeof(HintEntry), &text, sizeof(text));
        RefreshHints(menu);
        return;
    }
    if (!alloc::EnsureArrayCapacity(context, arrayAt, sizeof(HintEntry), 1) ||
        !ue3::ReadBytes(arrayAt, &h, sizeof(h)) || !alloc::NewString(context, label, &text)) {
        return;
    }
    HintEntry ours{};
    ours.commandName = text;
    ours.inputAlias[0] = YButtonAlias();
    ours.flags = 1;
    ue3::WriteBytes(h.data + h.num * sizeof(HintEntry), &ours, sizeof(ours));
    ++h.num;
    ue3::WriteBytes(arrayAt, &h, sizeof(h));
    RefreshHints(menu);
}

void ToggleAutoConnect() {
    g_autoConnect = !g_autoConnect;
    g_hintChanged = true;
    apclient::SetAutoConnect(g_autoConnect);
}

// CommandName of the first entry of a hint array.
std::wstring FirstHintName(const void* arrayAt) {
    ue3::ArrayHeader h{};
    HintEntry e{};
    if (!ue3::ReadBytes(arrayAt, &h, sizeof(h)) || h.num < 1 || !ue3::ReadBytes(h.data, &e, sizeof(e))) return {};
    std::wstring name(
        static_cast<std::size_t>(e.commandName.num > 1 && e.commandName.num < 64 ? e.commandName.num - 1 : 0), L'\0');
    if (!name.empty()) ue3::ReadBytes(e.commandName.data, name.data(), name.size() * sizeof(wchar_t));
    return name;
}

// PlayerInput.bUsingGamepad of the player: the input device that the hints show.
bool UsingGamepad() {
    static const void* cls = nullptr;
    if (!ue3::IsObject(cls)) cls = ue3::FindClass("XPlayerInput");
    bool gamepad = false;
    ue3::ForEachObjectOfClass(cls, [&](int, const void* input) {
        if (ue3::ObjectName(input).rfind("Default__", 0) != 0 && BoolProperty(input, "bUsingGamepad")) gamepad = true;
    });
    return gamepad;
}

// Legacy: keeps the 2K box's "[Y] ARCHIPELAGO" hint shown, keyboard included. Set again when the game
// hid it, when the input device changes, and when the focus moves (set without the focus, it has no icon).
void UpdateMenuHint() {
    if (!Current().utilityShowHint) return;
    static const void* cls = nullptr;
    if (!ue3::IsObject(cls)) cls = ue3::FindClass("XMenuLevelUtilityScreen");
    static int lastGamepad = -1;
    static std::map<const void*, std::array<std::int32_t, 3>> lastFocus;  // per hint container
    if (lastFocus.size() > 64) lastFocus.clear();                         // a new box each visit
    const int gamepad = UsingGamepad() ? 1 : 0;
    const bool deviceChanged = gamepad != lastGamepad;
    lastGamepad = gamepad;
    ue3::ForEachObjectOfClass(cls, [&](int, const void* screen) {
        if (ue3::PathName(screen).rfind("Transient.", 0) != 0 || !MovieOpen(screen)) return;
        const auto* bytes = static_cast<const std::uint8_t*>(screen);
        ue3::Property hintsProp, entriesProp, contextProp, matineeProp, currentProp;
        std::uint8_t matinee = 1;
        if (!ue3::FindProperty(screen, "TwoKButtonHints", &hintsProp) ||
            !ue3::FindProperty(screen, "TwoKLinkButtonHintEntries", &entriesProp) ||
            !ue3::FindProperty(screen, "OverrideContext", &contextProp) ||
            !ue3::FindProperty(screen, "FrontEndMatineeState", &matineeProp) ||
            !ue3::ReadBytes(bytes + matineeProp.offset, &matinee, sizeof(matinee)) || matinee != 0) {
            return;  // matinee: the screen shows its cancel hint only
        }
        void* hints = const_cast<void*>(ue3::ObjectField(screen, hintsProp));
        if (!ue3::IsObject(hints) || FirstHintName(bytes + entriesProp.offset) != kButtonLabel ||
            BoolProperty(hints, "bButtonHintIsTemporarilyHidden") ||
            !ue3::FindProperty(hints, "CurrentButtonHintEntries", &currentProp)) {
            return;
        }
        ue3::Property focusProp;
        std::int32_t focus[3] = {};  // MovieWithInputFocus, bButtonHintMovieIsFocusMovie
        if (ue3::FindProperty(hints, "MovieWithInputFocus", &focusProp)) {
            ue3::ReadBytes(static_cast<const std::uint8_t*>(hints) + focusProp.offset, focus, 2 * sizeof(focus[0]));
        }
        focus[2] = BoolProperty(hints, "bButtonHintMovieIsFocusMovie") ? 1 : 0;
        std::array<std::int32_t, 3>& seen = lastFocus[hints];
        const bool focusChanged = !std::equal(seen.begin(), seen.end(), focus);
        std::copy(focus, focus + 3, seen.begin());
        if (deviceChanged || focusChanged || GfxString(hints, "_visible") != L"true" ||
            FirstHintName(static_cast<const std::uint8_t*>(hints) + currentProp.offset) != kButtonLabel) {
            ue3::Property force;
            std::uint32_t bits = 0;
            if (ue3::FindProperty(hints, "bForceUpdateOfNextButtonHints", &force)) {
                auto* at = static_cast<std::uint8_t*>(hints) + force.offset;
                if (ue3::ReadBytes(at, &bits, sizeof(bits))) {
                    bits |= force.boolMask;
                    ue3::WriteBytes(at, &bits, sizeof(bits));
                }
            }
            void* context = nullptr;
            ue3::ReadBytes(bytes + contextProp.offset, &context, sizeof(context));
            using SetHints_t = void(__fastcall*)(void* hints, void* edx, const void* entries, void* context);
            void* const* vtable = *static_cast<void* const* const*>(hints);
            reinterpret_cast<SetHints_t>(vtable[kHintsContainerSetSlot])(hints, nullptr, bytes + entriesProp.offset,
                                                                         context);
        }
        Fn<SetVisible_t>(Current().rvaGFxSetVisible)(hints, nullptr, 1);
    });
}

void AutoConnectAtStart() {
    static bool done = false;
    if (done) return;
    done = true;
    if (g_autoConnect && apclient::GetState() == apclient::State::Idle && apclient::ConnectSaved()) {
        Log("apmenu: auto-connect with the saved login");
    }
}

// Ctrl+V / Shift+Insert: the game's Flash can't reach the Windows clipboard, so we append to the
// selected field ourselves (row 0 address, 1 password).
std::wstring ClipboardText() {
    std::wstring text;
    if (!OpenClipboard(nullptr)) return text;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* data = static_cast<const wchar_t*>(GlobalLock(h))) {
            text = data;
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    for (wchar_t& c : text) {
        if (c < 0x20) c = L' ';  // line breaks, tabs
    }
    const std::size_t first = text.find_first_not_of(L' '), last = text.find_last_not_of(L' ');
    return first == std::wstring::npos ? std::wstring() : text.substr(first, last - first + 1);
}

bool GameHasFocus() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

void HandlePaste() {
    static bool wasDown = false;
    const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool down = (ctrl && (GetAsyncKeyState('V') & 0x8000)) || (shift && (GetAsyncKeyState(VK_INSERT) & 0x8000));
    const bool pressed = down && !wasDown;
    wasDown = down;
    if (!pressed || g_openMenus.empty() || !GameHasFocus()) return;
    for (void* menu : g_openMenus) {
        if (menu == OpenForm()) {
            void* list = Fn<FindWidget_t>(Current().rvaMenuFindList)(menu, nullptr, Name(Current().rvaNameAccountList));
            PasteInForm(menu, list ? (Fn<SelectedIndex_t>(Current().rvaListSelectedIndex)(list, nullptr) & 0xFF) : -1,
                        ClipboardText());
            continue;
        }
        if (!AccountMenuOpen(menu)) continue;
        void* list = Fn<FindWidget_t>(Current().rvaMenuFindList)(menu, nullptr, Name(Current().rvaNameAccountList));
        const int row = list ? (Fn<SelectedIndex_t>(Current().rvaListSelectedIndex)(list, nullptr) & 0xFF) : -1;
        const std::uintptr_t field = row == 0   ? Current().rvaNameAccountEmail
                                     : row == 1 ? Current().rvaNameAccountPassword
                                                : 0;
        const std::wstring paste = field ? ClipboardText() : std::wstring();
        if (!paste.empty()) WriteField(menu, field, ReadField(menu, field) + paste);
    }
}

// ActionScript call with string arguments. Returns a string result, else "type N", empty on failure.
std::string GfxCall(void* obj, const char* method, const std::vector<std::string>& args) {
    if (!Current().rvaGFxInvoke || !ue3::IsObject(obj)) return {};
    const auto* value = reinterpret_cast<const GfxValue*>(static_cast<std::uint8_t*>(obj) + kGfxObjectValue);
    if (!value->iface) return {};
    std::vector<GfxValue> values;
    for (const std::string& arg : args) values.push_back({nullptr, kGfxString, arg.c_str()});
    GfxValue result{};
    if (!Fn<GfxInvoke_t>(Current().rvaGFxInvoke)(value->iface, nullptr, value->data, &result, method,
                                                 values.empty() ? nullptr : values.data(), values.size(),
                                                 (value->type & kGfxTypeMask) == kGfxClip)) {
        return {};
    }
    std::string text = "type " + std::to_string(result.type & kGfxTypeMask);
    if ((result.type & kGfxTypeMask) == kGfxString && result.data) {
        const void* chars = result.data;
        if (result.type & kGfxManaged) chars = *static_cast<const char* const*>(result.data);
        if (chars) text = static_cast<const char*>(chars);
    }
    if (result.type & kGfxManaged)
        Fn<GfxRelease_t>(Current().rvaGFxRelease)(result.iface, nullptr, &result, result.data);
    return text;
}

// ---- Legacy login screen ----------------------------------------------------------------------
// The account screen (QR code) is hidden and opens XTwoKCreateAccountMenu, which kept the 2022 look
// (e-mail field and SUBMIT). The mod copies the e-mail row for the password and SUBMIT for DISCONNECT.

constexpr const char* kFormFields[2] = {"InputTextEmail", "InputTextPassword"};
constexpr double kFormRowStep = 60;
constexpr double kFormButtonsGap = 30;  // extra space above CONNECT
constexpr DWORD kFormOpenTimeout = 5000;
constexpr DWORD kFormReturnDelay = 2000;

struct LegacyForm {
    enum class State { None, Opening, Open, Leaving, Closed };
    State state = State::None;
    void* owner = nullptr;  // account screen
    void* menu = nullptr;   // XTwoKCreateAccountMenu
    DWORD since = 0;
    bool laidOut = false;
    bool utilityHidden = false;
    DWORD closedAt = 0;
};
LegacyForm g_form;

// TArray of FStrings or of list items (32 bytes).
struct GameArray {
    void* data;
    std::int32_t num;
    std::int32_t max;
};
using LabelsToItems_t = void(__cdecl*)(const GameArray* labels, GameArray* items);
using SetListItems_t = void(__fastcall*)(void* list, void* edx, const GameArray* items);
using FreeListItems_t = void(__fastcall*)(GameArray* items, void* edx);

void* MovieVariable(void* movie, const char* path) {
    if (!Current().rvaMovieGetVariableObject) return nullptr;
    void* obj = Fn<GetVariableObject_t>(Current().rvaMovieGetVariableObject)(movie, nullptr, path, nullptr);
    return ue3::IsObject(obj) ? obj : nullptr;
}

void* FormClip(void* form, const std::string& name) {
    return MovieVariable(form, ("/RootMovieClip/" + name).c_str());
}

void SetGfxString(void* gfx, const char* member, const std::wstring& text) {
    std::wstring copy = text;
    const FString value{copy.data(), static_cast<std::int32_t>(copy.size() + 1),
                        static_cast<std::int32_t>(copy.size() + 1)};
    Fn<SetString_t>(Current().rvaGFxSetString)(gfx, nullptr, member, &value);
}

void SetGfxNumber(void* gfx, const char* member, double value) {
    SetGfxString(gfx, member, std::to_wstring(value));
}

// The widget bound to a name in ClikWidgetBindingHandler (the game's lookup crashes when unbound).
void* BoundWidget(void* menu, std::uintptr_t nameRva) {
    ue3::Property p;
    ue3::ArrayHeader h{};
    if (!ue3::FindProperty(menu, "ClikWidgetBindingHandler", &p) ||
        !ue3::ReadBytes(static_cast<const std::uint8_t*>(menu) + p.offset, &h, sizeof(h)) || h.num <= 0 ||
        h.num > 256) {
        return nullptr;
    }
    struct Entry {
        std::int32_t name[2];
        void* widget;
    };
    std::vector<Entry> entries(static_cast<std::size_t>(h.num));
    if (!ue3::ReadBytes(h.data, entries.data(), entries.size() * sizeof(Entry))) return nullptr;
    std::int32_t name[2] = {};
    std::memcpy(name, Name(nameRva), sizeof(name));
    for (const Entry& e : entries) {
        if (e.name[0] == name[0] && e.name[1] == name[1]) return e.widget;
    }
    return nullptr;
}

bool FormOpen(void* form) {
    return ue3::IsObject(form) && ue3::ClassName(form) == "XTwoKCreateAccountMenu" && MovieOpen(form);
}

void* FindOpenForm() {
    static const void* cls = nullptr;
    if (!ue3::IsObject(cls)) cls = ue3::FindClass("XTwoKCreateAccountMenu");
    void* found = nullptr;
    ue3::ForEachObjectOfClass(cls, [&](int, const void* obj) {
        if (MovieOpen(obj)) found = const_cast<void*>(obj);
    });
    return found;
}

void* OpenForm() {
    return g_form.state == LegacyForm::State::Open && g_form.laidOut && FormOpen(g_form.menu) ? g_form.menu : nullptr;
}

// The main menu's promo and 2K box draw over the form.
void ShowUtilityScreen(bool visible) {
    static const void* cls = nullptr;
    if (!ue3::IsObject(cls)) cls = ue3::FindClass("XMenuLevelUtilityScreen");
    ue3::ForEachObjectOfClass(cls, [&](int, const void* screen) {
        if (ue3::PathName(screen).rfind("Transient.", 0) != 0 || !MovieOpen(screen)) return;
        if (void* root = MovieVariable(const_cast<void*>(screen), "_root")) {
            Fn<SetVisible_t>(Current().rvaGFxSetVisible)(root, nullptr, visible);
        }
    });
}

// Once the game filled its list: the 4 rows and the saved login.
bool LayOutForm(void* form) {
    void* list = BoundWidget(form, Current().rvaNameAccountList);
    void* listClip = FormClip(form, "TwoKMenuScrollingList");
    void* addressRow = FormClip(form, "ListInstance1");
    void* submitRow = FormClip(form, "ListInstance2");
    void* address = FormClip(form, kFormFields[0]);
    if (!list || !listClip || !addressRow || !submitRow || !address || GfxString(submitRow, "label").empty()) {
        return false;
    }
    // The list finds its renderers by name: ListInstance1..4.
    GfxCall(addressRow, "duplicateMovieClip", {"ListInstanceP", "500"});
    GfxCall(submitRow, "duplicateMovieClip", {"ListInstanceD", "501"});
    GfxCall(address, "duplicateMovieClip", {kFormFields[1], "502"});
    void* passwordRow = FormClip(form, "ListInstanceP");
    void* disconnectRow = FormClip(form, "ListInstanceD");
    void* password = FormClip(form, kFormFields[1]);
    if (!passwordRow || !disconnectRow || !password) {
        Log("apmenu: cannot copy the rows of the login screen");
        return true;  // not again
    }
    SetGfxString(submitRow, "_name", L"ListInstance3");
    SetGfxString(passwordRow, "_name", L"ListInstance2");
    SetGfxString(disconnectRow, "_name", L"ListInstance4");
    const double rowY = GfxNumber(addressRow, "_y"), fieldY = GfxNumber(address, "_y");
    SetGfxNumber(passwordRow, "_y", rowY + kFormRowStep);
    SetGfxNumber(password, "_x", GfxNumber(address, "_x"));
    SetGfxNumber(password, "_y", fieldY + kFormRowStep);
    SetGfxNumber(submitRow, "_y", rowY + 2 * kFormRowStep + kFormButtonsGap);
    SetGfxNumber(disconnectRow, "_y", rowY + 3 * kFormRowStep + kFormButtonsGap);
    SetGfxString(password, "password", L"true");
    // Emptied first, else the setter detaches the original rows from the mouse.
    SetGfxString(listClip, "renderers", L"");
    SetGfxString(listClip, "rendererInstanceName", L"ListInstance");
    std::wstring labels[4] = {g_language->text[kAddressLabel], g_language->text[kPasswordLabel],
                              g_language->text[kConnectButton], g_language->text[kDisconnectButton]};
    FString strings[4];
    for (int i = 0; i < 4; ++i) {
        const auto n = static_cast<std::int32_t>(labels[i].size() + 1);
        strings[i] = {labels[i].data(), n, n};
    }
    const GameArray in{strings, 4, 4};
    GameArray items{};
    Fn<LabelsToItems_t>(Current().rvaListLabelsToItems)(&in, &items);
    Fn<SetListItems_t>(Current().rvaListSetItems)(list, nullptr, &items);
    Fn<FreeListItems_t>(Current().rvaListFreeItems)(&items, nullptr);
    std::string savedAddress, savedPassword;
    apclient::Saved(&savedAddress, &savedPassword);
    SetGfxString(address, "text", Wide(savedAddress));
    SetGfxString(password, "text", Wide(savedPassword));
    Log("apmenu: login screen ready");
    return true;
}

std::wstring FormValue(void* form, int field) {
    void* clip = FormClip(form, kFormFields[field]);
    return clip ? GfxString(clip, "text") : std::wstring();
}

void FocusFormField(void* form, int field) {
    if (void* selection = MovieVariable(form, "Selection")) {
        GfxCall(selection, "setFocus", {std::string("_level0.RootMovieClip.") + kFormFields[field] + ".textField"});
    }
}

void PasteInForm(void* form, int row, const std::wstring& text) {
    if (row != 0 && row != 1) return;
    if (void* clip = FormClip(form, kFormFields[row])) SetGfxString(clip, "text", GfxString(clip, "text") + text);
}

void HideAccountScreen(void* account) {
    if (void* root = MovieVariable(account, "_root")) Fn<SetVisible_t>(Current().rvaGFxSetVisible)(root, nullptr, 0);
}

// Back from the form, a new account screen opens: it goes straight back to the main menu.
void ResetFormOnOpen(void* account) {
    if (g_form.state == LegacyForm::State::Open &&
        (!g_form.closedAt || GetTickCount() - g_form.closedAt < kFormReturnDelay)) {
        g_form.state = LegacyForm::State::Leaving;
        g_form.owner = account;
        return;
    }
    if (g_form.utilityHidden) ShowUtilityScreen(true);
    g_form = {};
}

void StepForm(void* account) {
    const auto state = g_form.state;
    if (state != LegacyForm::State::None && state != LegacyForm::State::Leaving) return;
    HideAccountScreen(account);
    if (state == LegacyForm::State::None) {
        if (!g_form.utilityHidden) ShowUtilityScreen(false);
        g_form = {LegacyForm::State::Opening, account, nullptr, GetTickCount(), false, true};
        Fn<FollowLink_t>(Current().rvaMenuFollowLink)(account, nullptr, Current().accountFormLink, 1, 0);
    } else {
        g_form.state = LegacyForm::State::Closed;
        Fn<GoBack_t>(Current().rvaMenuGoBack)(account, nullptr, 0);
    }
}

// Game thread, every frame.
void UpdateForm() {
    if (g_form.state == LegacyForm::State::Opening) {
        if (void* form = FindOpenForm()) {
            g_form.menu = form;
            g_form.state = LegacyForm::State::Open;
        } else if (GetTickCount() - g_form.since > kFormOpenTimeout) {
            Log("apmenu: the login screen did not open");
            g_form.state = LegacyForm::State::Closed;
            if (MovieOpen(g_form.owner)) Fn<GoBack_t>(Current().rvaMenuGoBack)(g_form.owner, nullptr, 0);
        }
        return;
    }
    const bool open = g_form.state == LegacyForm::State::Open && FormOpen(g_form.menu);
    if (g_form.state == LegacyForm::State::Open && !open && !g_form.closedAt) g_form.closedAt = GetTickCount();
    if (open != g_form.utilityHidden) {
        g_form.utilityHidden = open;
        ShowUtilityScreen(!open);
    }
    if (open && !g_form.laidOut) g_form.laidOut = LayOutForm(g_form.menu);
}

void __fastcall FormAcceptDetour(void* self, void* edx) {
    if (self != g_form.menu || !g_form.laidOut) {
        g_formAccept(self, edx);
        return;
    }
    void* list = BoundWidget(self, Current().rvaNameAccountList);
    const int row = list ? (Fn<SelectedIndex_t>(Current().rvaListSelectedIndex)(list, nullptr) & 0xFF) : -1;
    if (row == kAccountRowAddress || row == kAccountRowPassword) {
        FocusFormField(self, row);
    } else if (row == kAccountRowConnect) {
        ConnectWith(self, FormValue(self, 0), FormValue(self, 1));
    } else if (row == kAccountRowCreate) {
        OnDisconnectPressed(self);
    }
}

// The form only has the 2K wait window: messages patch its type to the OK one.
struct FormModal {
    int id = 0;
    Modal kind = Modal::Info;
};
FormModal g_formModal;

void ShowFormModal(void* form, Modal kind, const std::wstring& body) {
    const bool message = kind != Modal::Wait;
    std::wstring ok;
    if (message) {
        FString value{};
        g_localize(&value, L"DNAGeneral", L"BUTTON_OK", L"UserInterface", nullptr, 1);
        ok = TakeString(value);
        if (ok.empty()) ok = L"OK";
    }
    {
        std::lock_guard<std::mutex> lock(g_overrideMutex);
        g_temporary.clear();
        g_temporary[L"DNAGeneral/TITLE_2KACCOUNT"] = L"ARCHIPELAGO";
        if (message) {
            g_temporary[L"DNAGeneral/STATE_1"] = body;
            g_temporary[L"DNAGeneral/BUTTON_CANCEL"] = ok;
        }
    }
    // push 8 -> push 3 for this call.
    auto* type = reinterpret_cast<std::uint8_t*>(Base() + Current().rvaFormShowWait + Current().formModalTypeOffset);
    DWORD protect = 0;
    const bool patch = message && type[-1] == 0x6A && type[0] == kWaitModalType &&
                       VirtualProtect(type, 1, PAGE_EXECUTE_READWRITE, &protect);
    if (patch) {
        *type = kMessageModalType;
        FlushInstructionCache(GetCurrentProcess(), type, 1);
    }
    Fn<NoArg_t>(Current().rvaFormShowWait)(form, nullptr);
    if (patch) {
        *type = kWaitModalType;
        FlushInstructionCache(GetCurrentProcess(), type, 1);
        VirtualProtect(type, 1, protect, &protect);
    }
    {
        std::lock_guard<std::mutex> lock(g_overrideMutex);
        g_temporary.clear();
    }
    g_formModal = {*WaitIdField(form), kind};
}

void __fastcall FormWaitCallbackDetour(void* self, void* edx, int modalId, int result, int index) {
    if (!modalId || modalId != g_formModal.id) {
        if (!OnWaitClosed(self, modalId)) g_formWaitCallback(self, edx, modalId, result, index);
        return;
    }
    const Modal kind = g_formModal.kind;
    g_formModal = {};
    if (kind == Modal::Wait) {
        OnWaitClosed(self, modalId);
        return;
    }
    if (*WaitIdField(self) == modalId) *WaitIdField(self) = 0;
    if (kind == Modal::Success) Fn<GoBack_t>(Current().rvaMenuGoBack)(self, nullptr, 1);
}

// Replaces XTwoKAccountMenu::Tick, which polls the 2K link.
void __fastcall AccountTickDetour(void* self, void* edx, float deltaTime) {
    Fn<Tick_t>(Current().rvaMenuTick)(self, edx, deltaTime);
    StepForm(self);
}

// The form's own Tick would close our modal windows.
void __fastcall FormTickDetour(void* self, void* edx, float deltaTime) {
    if (self == g_form.menu) {
        Fn<Tick_t>(Current().rvaMenuTick)(self, edx, deltaTime);
    } else {
        g_formTick(self, edx, deltaTime);
    }
}

void FollowPendingConnection() {
    if (g_queued.menu) {
        if (LoginMenuOpen(g_queued.menu)) ShowModal(g_queued.menu, g_queued.kind, g_queued.body);
        g_queued = {};
    }
    if (!g_pendingMenu) return;
    const apclient::State state = apclient::GetState();
    if (state == apclient::State::Connecting) return;
    void* menu = g_pendingMenu;
    g_pendingMenu = nullptr;
    CloseWait(menu);
    if (!LoginMenuOpen(menu)) return;
    if (state == apclient::State::Connected) {
        g_queued = {menu, Modal::Success, Text(kConnected)};
    } else {
        g_queued = {menu, Modal::Error, Text(FailureMessage(apclient::LastFailure()))};
    }
}

}  // namespace

void Tick(const void* context) {
    static bool installed = false, failed = false;
    if (!installed && !failed) {
        DetectLanguage();
        {
            std::lock_guard<std::mutex> lock(g_overrideMutex);
            g_fixed[L"XTwoKAccountMenu/SA01_TITLE_1"] = L"ARCHIPELAGO";
            g_fixed[L"DNAGeneral/FORM_EMAIL"] = g_language->text[kAddressLabel];
            g_fixed[L"XTwoKAccountMenu/SA01_BUTTON_1"] = g_language->text[kDisconnectButton];
            g_fixed[L"XTwoKCreateAccountMenu/SA02_TITLE_1"] = L"ARCHIPELAGO";
        }
        installed = InstallHooks();
        failed = !installed;
        g_autoConnect = apclient::AutoConnectEnabled();
    }
    if (!installed) return;
    AutoConnectAtStart();
    UpdateForm();
    aptexture::ReplaceAccountEmblem(context);
    FollowPendingConnection();
    HandlePaste();
    static DWORD last = 0;
    const DWORD now = GetTickCount();
    if (now - last >= 500 || g_hintChanged) {
        last = now;
        g_hintChanged = false;
        PrefillOpenMenus();
        for (void* menu : g_openMenus) {
            UpdateAutoConnectHint(context, menu);
        }
        static int slow = 0;
        if (++slow % 2 == 0) RelabelHints(context);
        UpdateMenuBadge();
        UpdateMenuHint();
    }
}

bool Command(const std::string& cmd, const std::string& line, const std::function<void(const std::string&)>& reply) {
    if (cmd == "followlink") {  // followlink #menu n: output n of the screen flow
        std::istringstream in(line);
        std::string word, target;
        int link = -1;
        in >> word >> target >> link;
        void* menu = target.size() > 1 && target[0] == '#'
                         ? const_cast<void*>(ue3::GlobalObject(std::atoi(target.c_str() + 1)))
                         : nullptr;
        if (!ue3::IsObject(menu) || link < 0) {
            reply("err usage: followlink #menu n");
            return true;
        }
        Fn<FollowLink_t>(Current().rvaMenuFollowLink)(menu, nullptr, link, 1, 1);
        reply("followed " + std::to_string(link));
        return true;
    }
    if (cmd != "gfxget" && cmd != "gfxset" && cmd != "gfxvis" && cmd != "gfxcall") return false;
    std::istringstream in(line);
    std::string word, target, member, value;
    in >> word >> target >> member;
    std::getline(in >> std::ws, value);
    void* obj = target.size() > 1 && target[0] == '#'
                    ? const_cast<void*>(ue3::GlobalObject(std::atoi(target.c_str() + 1)))
                    : nullptr;
    const std::size_t colon = target.find(':');
    if (ue3::IsObject(obj) && colon != std::string::npos) {
        obj = Current().rvaMovieGetVariableObject ? Fn<GetVariableObject_t>(Current().rvaMovieGetVariableObject)(
                                                        obj, nullptr, target.c_str() + colon + 1, nullptr)
                                                  : nullptr;
    }
    if (!ue3::IsObject(obj) || member.empty()) {
        reply("err usage: " + cmd + " #object[:/path] " + (cmd == "gfxvis" ? "0|1" : "member") +
              (cmd == "gfxset" ? " value" : ""));
        return true;
    }
    if (cmd == "gfxcall") {  // gfxcall #obj[:/path] method [args...]: string arguments
        std::vector<std::string> args;
        std::istringstream rest(value);
        for (std::string arg; rest >> arg;) args.push_back(arg == "\"\"" ? std::string() : arg);
        const std::string result = GfxCall(obj, member.c_str(), args);
        reply("gfx " + target + "." + member + "() = \"" + result + "\"");
        return true;
    }
    if (cmd == "gfxvis") {
        Fn<SetVisible_t>(Current().rvaGFxSetVisible)(obj, nullptr, member != "0");
        reply("gfx " + target + " visible " + member);
        return true;
    }
    if (cmd == "gfxset") {
        std::wstring copy = Wide(value);
        const FString text{copy.data(), static_cast<std::int32_t>(copy.size() + 1),
                           static_cast<std::int32_t>(copy.size() + 1)};
        Fn<SetString_t>(Current().rvaGFxSetString)(obj, nullptr, member.c_str(), &text);
    }
    FString out{};
    Fn<GetString_t>(Current().rvaGFxGetString)(obj, nullptr, &out, member.c_str());
    reply("gfx " + target + "." + member + " = \"" + Utf8(TakeString(out)) + "\"");
    return true;
}

bool Intercept(void* self, const void* func) {
    static std::unordered_map<const void*, bool> isY;  // per UFunction (several classes declare one)
    auto it = isY.find(func);
    if (it == isY.end()) it = isY.emplace(func, ue3::ObjectName(func) == "OnYTriangleButtonPress").first;
    if (!it->second) return false;
    const std::string cls = ue3::ClassName(self);
    if (cls != "XTwoKAccountMenu" && (cls != "XTwoKCreateAccountMenu" || self != OpenForm())) return false;
    ToggleAutoConnect();
    return true;  // the 2K code of this key is never called
}

const char* LanguageCode() {
    return g_language ? g_language->code : "INT";
}

void SetText(const std::wstring& section, const std::wstring& key, const std::wstring& text) {
    std::lock_guard<std::mutex> lock(g_overrideMutex);
    if (text.empty()) {
        g_fixed.erase(section + L"/" + key);
    } else {
        g_fixed[section + L"/" + key] = text;
    }
}

}  // namespace bsap::apmenu
