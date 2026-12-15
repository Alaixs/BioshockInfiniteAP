#pragma once

// Supported Steam builds of BioShockInfinite.exe, recognized by their PE fingerprint; any other
// build leaves the mod off. RVA = address - image base (the Legacy build has ASLR).
//
// - steam-win32-20220511: first values from bioshock-infinite-headtracking (itsloopyo, MIT), the
//   rest from a disassembler.
// - steam-legacy-20261112 (Legacy Edition, 2026-12-11): every address moved. Found by matching
//   functions to the 2022 build (named natives, strings, vtables, call graph) and comparing both
//   disassemblies.

#include <cstddef>
#include <cstdint>

namespace bsap::build {

struct Build {
    const char* name;

    // PE fingerprint of the exe.
    std::uint32_t timeDateStamp;
    std::uint32_t sizeOfImage;

    // APlayerController::GetPlayerViewPoint(FVector& out_Location, FRotator& out_Rotation)
    // __thiscall, called many times per frame on the game thread.
    std::uintptr_t rvaGetPlayerViewPoint;
    // Return address of its call from CalcSceneView: once per rendered frame, our "tick".
    std::uintptr_t rvaSceneViewCallSite;

    // UE3 object model: FNameEntry** and UObject** tables (TArray Data, Num). GObjects was found by
    // scanning the running game for a TArray whose elements each hold their own index at +0x04.
    std::uintptr_t rvaGNamesData;
    std::uintptr_t rvaGNamesNum;
    std::uintptr_t rvaGObjectsData;
    std::uintptr_t rvaGObjectsNum;
    // UObject::ProcessEvent itself (vtable slot kProcessEventSlot). AActor's ends up here, so hooking
    // it sees every UnrealScript call.
    std::uintptr_t rvaUObjectProcessEvent;

    // Plays an actor's XEffectContainer (sound, visuals...). __thiscall(actor), 12 arguments: the
    // effect then 11 zeros. Found in the vending code, which calls it with the machine's
    // PurchaseSuccessEffect and PurchaseFailEffect.
    std::uintptr_t rvaPlayEffectContainer;

    // XVendingMachine::HasStock(int index): AvailableItems[index].AvailableStacksRemaining is -1 or
    // > 0. __thiscall, ret 4. Called by the filter building the list when the screen opens (row
    // missing if false), by the creation of a screen row and by its update ("sold" if false). The
    // mod answers false to the last two (return addresses below) for a bought AP row, so the game
    // itself shows it as sold.
    std::uintptr_t rvaVendingHasStock;
    std::uintptr_t rvaHasStockFromRowInit;
    std::uintptr_t rvaHasStockFromRowUpdate;
    // XVendingMachine: is the row valid for the player? int __thiscall(controller, index), ret 8,
    // called before HasStock at the same three places. False for gear the player already owns.
    std::uintptr_t rvaVendingItemAvailable;

    // XReactiveActor: empties the container's LootList (state 4), then hides it and fires its Kismet
    // events, as the Infusion screen does once the item is given. __thiscall, no argument.
    std::uintptr_t rvaReactiveActorSetLooted;
    // XPlayerController: opens a container's search screen, one function per screen type (archetype
    // fields of the controller). __thiscall(Container), ret 4: they keep the container (field below)
    // and create the screen. The first is ClientOpenContainerSearchUI; the other two are called by
    // the native search code, the second one for the Infusion choice screen.
    std::uintptr_t rvaOpenContainerSearchUI[3];
    std::size_t controllerSearchedContainer;  // XPlayerController.CurrentSearchContainer

    // Designer player variables (XPlayerController.DesignerPlayerVariablesMap), saved with the
    // playthrough. __stdcall(PC, const FName*, ...): SetDPV(pc, name, value) creates the variable if
    // needed; HasDPV(pc, name); GetDPV(pc, name).
    std::uintptr_t rvaSetDPV;
    std::uintptr_t rvaHasDPV;
    std::uintptr_t rvaGetDPV;
    // FName(const TCHAR*, EFindName, bool): __thiscall, ret 0xC (FNAME_Add = 1).
    std::uintptr_t rvaFNameConstruct;

    // Infusion choice screen (XUnstableSelectionScreen), native: Accept (vtable +0x188, __thiscall,
    // returns 1 if accepted) gives the chosen item then marks the container looted; the choice
    // comes from the widget named by a global FName: FindWidget(screen, &name), IsValid(widget),
    // SelectedIndex(widget); OwnerController(screen): the screen's XPlayerController.
    std::uintptr_t rvaUnstableAccept;
    std::uintptr_t rvaScreenOwnerController;
    std::uintptr_t rvaScreenFindWidget;
    std::uintptr_t rvaSelectionWidgetName;
    std::uintptr_t rvaWidgetIsValid;
    std::uintptr_t rvaWidgetSelectedIndex;

    // Wwise audio engine (AK::SoundEngine), exported by the exe (decorated names in the export
    // table): LoadBank(const char*, AkMemPoolId, AkBankID&), UnloadBank(const char*, AkMemPoolId*),
    // RegisterGameObj(AkGameObjectID, const char*), Query::GetListenerPosition(index,
    // AkListenerPosition&), SetPosition(AkGameObjectID, const AkSoundPosition&, listener),
    // PostEvent(AkUniqueID, AkGameObjectID, flags, cb, cookie, n, ext, playingID).
    std::uintptr_t rvaAkLoadBank;
    std::uintptr_t rvaAkUnloadBank;
    std::uintptr_t rvaAkRegisterGameObj;
    std::uintptr_t rvaAkGetListenerPosition;
    std::uintptr_t rvaAkSetPosition;
    std::uintptr_t rvaAkPostEvent;

    // Game object of an ItemLookupID, as the inventory code looks it up (__thiscall on the global
    // manager, 64-bit id, ret 8). nullptr when not loaded: giving it then crashes the game.
    std::uintptr_t rvaItemResolve;
    std::uintptr_t rvaItemManager;
    // The same lookup for an inventory entry ({low, high} id in ecx, __thiscall). When Booker
    // changes pawn (zone change), the controller gives its weapon upgrades and gear to the new one
    // through it, without checking for nullptr: an item received before its level (Vox Heater
    // upgrade) crashes there. Return addresses of its calls from the upgrade and gear loops.
    std::uintptr_t rvaInventoryEntryResolve;
    std::uintptr_t rvaApplyUpgradeCallSite;
    std::uintptr_t rvaApplyGearCallSite;

    // UObject::LoadPackage(UPackage* Outer, const TCHAR* Name, DWORD LoadFlags, 0), __cdecl: loads a
    // whole package from disk, even in seek free mode (StaticLoadObject, so DynamicLoadObject,
    // refuses it). Found from the "FailedLoadPackage" string it reports; the game calls it at
    // startup with flags kLoadPackageFlags for its SLCDiff item package.
    std::uintptr_t rvaLoadPackage;

    // Textures created at runtime (Texture2D.Create): FUntypedBulkData::Lock(flags) -> void* and
    // Unlock(): __thiscall on the mip level (FTexture2DMipMap, data at the start of the struct), as
    // in UTexture2D::Init.
    std::uintptr_t rvaBulkDataLock;
    std::uintptr_t rvaBulkDataUnlock;

    // Game menus (the Archipelago login lives in the 2K account screen). Localize(out, Section, Key,
    // Package, LangExt, bOptional) -> FString*: __cdecl, `out` uninitialized. Every text of the 2K
    // screens and their modals goes through it.
    std::uintptr_t rvaLocalize;
    // GMalloc (FMalloc*), see kMallocSlotMalloc / kMallocSlotFree.
    std::uintptr_t rvaGMalloc;

    // XMainMenu: Y key / "2K ACCOUNT" button, vtable byte offset mainMenuOnYSlot (no argument),
    // the slot that execOnYTriangleButtonPress calls. The mod replaces that slot of XMainMenu's
    // vtable; rvaMainMenuOnY is what it holds before.
    // 2022: depending on the 2K state, it leads to the account screen (output kMainMenuAccountLink
    // of the screen flow) or to the 2K policies.
    // Legacy: one slot later; it starts the SSO login, then follows output 5 to the account screen.
    std::uintptr_t rvaMainMenuVtable;
    std::size_t mainMenuOnYSlot;
    std::uintptr_t rvaMainMenuOnY;
    // XSequentialMenu: follows output n of the screen flow, (n, 1, 1) like the game. __thiscall.
    // Legacy: a last argument of 0 skips the sound.
    std::uintptr_t rvaMenuFollowLink;
    // XSequentialMenu: CLIK widget / list by name (FName*), closing a modal (int* ID: closes it at
    // once and clears the ID).
    std::uintptr_t rvaMenuFindWidget;
    std::uintptr_t rvaMenuFindList;
    std::uintptr_t rvaMenuCloseModal;
    std::uintptr_t rvaListSelectedIndex;
    // GFxObject: GetString(FString* out, const char* member), SetString(const char* member,
    // FString*), SetVisible(bool), GetObject(const char* member, UClass* type) -> GFxObject*.
    // __thiscall.
    std::uintptr_t rvaGFxGetString;
    std::uintptr_t rvaGFxSetString;
    std::uintptr_t rvaGFxSetVisible;
    std::uintptr_t rvaGFxGetObject;
    std::uintptr_t rvaGFxObjectClass;  // UClass* GFxObject (global variable)
    // Legacy: GFxMoviePlayer::GetVariableObject(const char* path, UClass* type) -> GFxObject*,
    // __thiscall, ret 8 (XTwoKAccountMenu uses it for /RootMovieClip/ActivationCode).
    std::uintptr_t rvaMovieGetVariableObject;
    // Legacy: Scaleform ObjectInterface, __thiscall: Invoke(data, GFxValue* result, method, args,
    // count, isDisplayObject), ret 0x18; Release(GFxValue*, data). Found in ActionScriptVoid (0x602900).
    std::uintptr_t rvaGFxInvoke;
    std::uintptr_t rvaGFxRelease;
    // Names (global FNames) of the account screen's widgets: TwoKMenuScrollingList, InputTextEmail,
    // InputTextPassword. Found from the static initializers that build them from these strings.
    std::uintptr_t rvaNameAccountList;
    std::uintptr_t rvaNameAccountEmail;
    std::uintptr_t rvaNameAccountPassword;

    // XTwoKAccountMenu: AcceptOrSelect (vtable +0x16C; rows kAccountRow*), native modal windows and
    // the wait callback ((ModalID, Result, Index), ret 0xC, called by execWaitSSOLinkCallback).
    std::uintptr_t rvaAccountAcceptOrSelect;
    std::uintptr_t rvaAccountShowWait;  // TITLE_2KACCOUNT / STATE_1, Cancel button
    std::uintptr_t rvaAccountWaitCallback;
    std::uintptr_t rvaAccountShowError;    // (code)
    std::uintptr_t rvaAccountShowSuccess;  // SA03_TITLE_1 / SA03_BODY_1, OK = back to the menu
    // Error code shown as SA01_TITLE_2_ERROR / SA01_BODY_2.
    int accountErrorBadCredentials;
    // XTwoKAccountMenu: activation when the screen opens (vtable +0x12C, no argument). It sends the
    // screen straight back (GoBack(1)) when a 2K account is already linked or 2K is unavailable.
    // Found by logging GoBack's caller with a linked account.
    std::uintptr_t rvaAccountActivate;
    // XSequentialMenu::GoBack(bool sound), __thiscall, ret 4: back to the previous screen.
    std::uintptr_t rvaMenuGoBack;
    // Legacy: the account screen only shows a QR code; the login form is XTwoKCreateAccountMenu
    // (output accountFormLink). XTwoKAccountMenu::Tick (vtable +0x138) polls the 2K link: replaced
    // by XSequentialMenu's Tick.
    std::uintptr_t rvaAccountTick;
    std::uintptr_t rvaMenuTick;
    int accountFormLink;
    // XTwoKCreateAccountMenu::AcceptOrSelect (vtable 0x104552C +0x16C).
    std::uintptr_t rvaFormAcceptOrSelect;
    // XTwoKCreateAccountMenu's only modal window, the 2K wait (ID at kFormWaitModalId), the operand
    // of its `push kWaitModalType`, and its callback WaitSSOCreateAndLinkCallback (ret 0xC).
    std::uintptr_t rvaFormShowWait;
    std::size_t formModalTypeOffset;
    std::uintptr_t rvaFormWaitCallback;
    // XTwoKCreateAccountMenu::Tick (vtable +0x138): closes the kFormWaitModalId window (0x8EF1B0).
    std::uintptr_t rvaFormTick;
    // List filling, from XTwoKCreateAccountMenu's WidgetInitialized (0xA7C870): labels to items,
    // __cdecl(labels, out); SetDataProvider(items), __thiscall, ret 4; the items' destructor.
    std::uintptr_t rvaListLabelsToItems;
    std::uintptr_t rvaListSetItems;
    std::uintptr_t rvaListFreeItems;

    // XMenuLevelUtilityScreen: the main menu's "2K account" box (logo + "NOT LINKED" state), as its
    // native update sets it: the box (child "textField" = state), then the spinner and both logos,
    // which the mod hides.
    std::size_t utilityTwoKWidget;
    std::size_t utilityTwoKLoading;
    std::size_t utilityTwoKLogo;
    std::size_t utilityTwoKLogoOffline;
    // Legacy: click on that box, called by execOnTwoKButtonClicked. __thiscall(UtilityClickArgs).
    std::uintptr_t rvaUtilityTwoKClicked;
    // Legacy: the box's hints only show with a controller, the mod shows them itself.
    bool utilityShowHint;
    // Login screen frame top (808x128) that gets the Archipelago emblem (ap_emblem.h), and its movie.
    const char* emblemMovie;
    const char* emblemTexture;
};

inline constexpr Build kSteam20220511 = {
    "steam-win32-20220511",
    0x627BE455u,
    0x0124F000u,
    0x1E1350u,  // GetPlayerViewPoint
    0x26351Cu,  // SceneViewCallSite
    0xF9DFECu,  // GNamesData
    0xF9DFF0u,  // GNamesNum
    0xF8C15Cu,  // GObjectsData
    0xF8C160u,  // GObjectsNum
    // "pescan" gave slot 31 or 33; in a disassembler slot 31 ends with `ret 0xC` and the actor
    // version (0x59A150) calls 0x4CFE70, slot 31 of a plain UObject.
    0xCFE70u,
    0x3EE620u,                          // PlayEffectContainer
    0x7CFF90u,                          // VendingHasStock (filter call: return address 0x74B04D)
    0x766E20u,                          // HasStockFromRowInit
    0x769C97u,                          // HasStockFromRowUpdate
    0x7D13A0u,                          // VendingItemAvailable
    0x7BB0C0u,                          // ReactiveActorSetLooted
    {0x582290u, 0x582490u, 0x586150u},  // OpenContainerSearchUI (native search code: 0xBC9300/0xBC9313)
    0x1820u,                            // controllerSearchedContainer
    0x5293A0u,                          // SetDPV (DesignerPlayerVariablesMap @0x1AC4)
    0x527DA0u,                          // HasDPV
    0x529440u,                          // GetDPV
    0xC5E40u,                           // FNameConstruct
    0x748980u,                          // UnstableAccept
    0x7278E0u,                          // ScreenOwnerController
    0x727E10u,                          // ScreenFindWidget
    0x1004110u,                         // SelectionWidgetName
    0x75D030u,                          // WidgetIsValid
    0x75D020u,                          // WidgetSelectedIndex
    0xB71270u,                          // AkLoadBank
    0xB713E0u,                          // AkUnloadBank
    0xB70060u,                          // AkRegisterGameObj
    0xB6EB70u,                          // AkGetListenerPosition
    0xB70D50u,                          // AkSetPosition
    0xB73460u,                          // AkPostEvent
    0x80BF10u,                          // ItemResolve
    0x1006B48u,                         // ItemManager
    0x80D3A0u,                          // InventoryEntryResolve
    0x5877D6u,                          // ApplyUpgradeCallSite
    0x587855u,                          // ApplyGearCallSite
    // GUseSeekFreeLoading is dword 0x13835E0; the startup call is at 0x80EF29.
    0x10C880u,   // LoadPackage
    0xC4260u,    // BulkDataLock (UTexture2D::Init: 0x5BE310)
    0x834B0u,    // BulkDataUnlock
    0xF6500u,    // Localize
    0xF71CC8u,   // GMalloc (see appFree 0x482AE0)
    0xDF2018u,   // MainMenuVtable
    0x1A0u,      // mainMenuOnYSlot
    0x72D430u,   // MainMenuOnY (credits flags: +0x298 bits 0-1)
    0x743B00u,   // MenuFollowLink
    0x727E10u,   // MenuFindWidget
    0x727DD0u,   // MenuFindList
    0x727F70u,   // MenuCloseModal
    0x75D020u,   // ListSelectedIndex
    0x4598D0u,   // GFxGetString
    0x459B60u,   // GFxSetString
    0x453690u,   // GFxSetVisible (the 2K box update 0xCA9000 uses these)
    0x4598C0u,   // GFxGetObject
    0xFED2ACu,   // GFxObjectClass
    0u,          // MovieGetVariableObject: not needed
    0u,          // GFxInvoke: not needed
    0u,          // GFxRelease
    0x100AB88u,  // NameAccountList
    0x100AB90u,  // NameAccountEmail
    0x100AB98u,  // NameAccountPassword
    0x8F68D0u,   // AccountAcceptOrSelect
    0x8F5BD0u,   // AccountShowWait (modal ID: kAccountWaitModalId)
    0x8F5E40u,   // AccountWaitCallback
    0x8F49D0u,   // AccountShowError
    0x8F4FC0u,   // AccountShowSuccess
    0x2F,        // accountErrorBadCredentials
    0x8F2BE0u,   // AccountActivate (2K linked: 0x9CD7A0 on the 2K manager's +0x50)
    0x7430B0u,   // MenuGoBack
    0u,          // AccountTick: the 2022 screen has its fields
    0u,          // MenuTick
    0,           // accountFormLink
    0u,          // FormAcceptOrSelect
    0u,          // FormShowWait
    0u,          // formModalTypeOffset
    0u,          // FormWaitCallback
    0u,          // FormTick
    0u,          // ListLabelsToItems
    0u,          // ListSetItems
    0u,          // ListFreeItems
    0x1FCu,      // utilityTwoKWidget
    0x200u,      // utilityTwoKLoading
    0x204u,      // utilityTwoKLogo
    0x208u,      // utilityTwoKLogoOffline
    0u,          // UtilityTwoKClicked: no clickable box
    false,       // utilityShowHint: the game shows them
    "XTwoKAccountMenu",
    "XTwoKAccountMenu_I79",
};

inline constexpr Build kSteamLegacy20261112 = {
    "steam-legacy-20261112",
    0x6AF67D46u,
    0x014BB000u,
    0x3ABB80u,   // GetPlayerViewPoint
    0x3E3A40u,   // SceneViewCallSite
    0x13001B0u,  // GNamesData
    0x13001B4u,  // GNamesNum
    0x1311D54u,  // GObjectsData
    0x1311D58u,  // GObjectsNum
    0x27A920u,   // UObjectProcessEvent (slot 31 of the UObject and GFxObject vtables)
    0x5881D0u,   // PlayEffectContainer
    0x94F120u,   // VendingHasStock (filter call: return address 0x8C3E1D)
    0x8E1E09u,   // HasStockFromRowInit
    0x8E4CC3u,   // HasStockFromRowUpdate
    0x9509A0u,   // VendingItemAvailable
    0x93A780u,   // ReactiveActorSetLooted
    // OpenContainerSearchUI: the controller's fields moved by +0x10 (archetypes 0x1828, 0x1818,
    // 0x181C; screen 0x182C).
    {0x6E9440u, 0x6F25D0u, 0x6FBD60u},
    0x1830u,     // controllerSearchedContainer
    0x68EDD0u,   // SetDPV (DesignerPlayerVariablesMap @0x1AE0)
    0x68CB50u,   // HasDPV
    0x68D200u,   // GetDPV (0x68C390 next to it adds to the value, ret 0xC)
    0x22BCE0u,   // FNameConstruct
    0x8C2230u,   // UnstableAccept
    0x8A1540u,   // ScreenOwnerController
    0x8A12B0u,   // ScreenFindWidget (the lookup is inlined now, same result)
    0x1369F9Cu,  // SelectionWidgetName
    0x8D92D0u,   // WidgetIsValid
    0x8D92C0u,   // WidgetSelectedIndex
    0xD36E40u,   // AkLoadBank
    0xD3A5D0u,   // AkUnloadBank
    0xD38C60u,   // AkRegisterGameObj
    0xD3AA90u,   // AkGetListenerPosition
    0xD39970u,   // AkSetPosition
    0xD374C0u,   // AkPostEvent
    0x98AFC0u,   // ItemResolve
    0x136C9ACu,  // ItemManager
    0x98E5B0u,   // InventoryEntryResolve
    0x6F2312u,   // ApplyUpgradeCallSite
    0x6F23A2u,   // ApplyGearCallSite
    0x271250u,   // LoadPackage (startup calls: 0x98F72B, 0x98FA8A)
    0x272A70u,   // BulkDataLock
    0x29EE40u,   // BulkDataUnlock
    0x272450u,   // Localize
    0x12EDAECu,  // GMalloc (see appFree 0x2A5C90)
    0xFC8638u,   // MainMenuVtable
    0x1A4u,      // mainMenuOnYSlot
    0x8A5C60u,   // MainMenuOnY (credits flags: +0x2B4 bits 1-2)
    0x8BC5A0u,   // MenuFollowLink
    0x8A12B0u,   // MenuFindWidget
    0x8A1200u,   // MenuFindList
    0x8A3E20u,   // MenuCloseModal
    0x8D92C0u,   // ListSelectedIndex
    0x618180u,   // GFxGetString
    0x623FF0u,   // GFxSetString
    0x624AE0u,   // GFxSetVisible (the 2K box update is 0xA2C060)
    0x616FE0u,   // GFxGetObject
    0x1360CB8u,  // GFxObjectClass
    0x6193E0u,   // MovieGetVariableObject
    0x34D10u,    // GFxInvoke
    0x34040u,    // GFxRelease
    0x1370A84u,  // NameAccountList
    0x1370A8Cu,  // NameAccountEmail
    0x1370A94u,  // NameAccountPassword
    0xA7A250u,   // AccountAcceptOrSelect
    0xA7B9D0u,   // AccountShowWait
    0xA7BBD0u,   // AccountWaitCallback (0xA7BBB0, +0x214, is XTwoKCreateAccountMenu's)
    0xA7B120u,   // AccountShowError (0x34, 0x3C, 0x44, 0xD7 and 0xD8 give SA01_TITLE_2_ERROR)
    0xA7B670u,   // AccountShowSuccess
    0x34,        // accountErrorBadCredentials
    0xA7C250u,   // AccountActivate
    0x8BC510u,   // MenuGoBack
    0xA7BE00u,   // AccountTick
    0x8A3C60u,   // MenuTick
    0,           // accountFormLink
    0xA7A430u,   // FormAcceptOrSelect
    0xA7B7F0u,   // FormShowWait
    0xD9u,       // formModalTypeOffset (0xA7B8C8: push 8)
    0xA7BBB0u,   // FormWaitCallback
    0xA7C130u,   // FormTick
    0x8E2DB0u,   // ListLabelsToItems
    0x8AD9D0u,   // ListSetItems
    0x8ADEB0u,   // ListFreeItems
    0x208u,      // utilityTwoKWidget: TwoKButtonLabel (XMenuLevelUtilityScreen grew by 0x38)
    0x20Cu,      // utilityTwoKLoading: TwoKButtonIconLinked
    0x210u,      // utilityTwoKLogo: TwoKButtonIconNotLinked
    0x214u,      // utilityTwoKLogoOffline: TwoKButtonSpinner
    0xA2CD60u,   // UtilityTwoKClicked
    true,        // utilityShowHint
    "XTwoKCreateAccountMenu",
    "XTwoKCreateAccountMenu_I77",  // same picture as the 2022 I79
};

inline const Build* const kBuilds[] = {&kSteam20220511, &kSteamLegacy20261112};

// The build in use, chosen once at startup (before any hook) by dllmain.
inline const Build* g_current = nullptr;

inline const Build* Detect(std::uint32_t timeDateStamp, std::uint32_t sizeOfImage) {
    for (const Build* b : kBuilds) {
        if (b->timeDateStamp == timeDateStamp && b->sizeOfImage == sizeOfImage) return b;
    }
    return nullptr;
}

inline const Build& Current() {
    return *g_current;
}

// Same in every supported build (checked in the Legacy one against the 2022 one).

// ProcessEvent(UFunction*, void* Parms, void* Result) vtable slot.
constexpr int kProcessEventSlot = 31;
// UFunction: FunctionFlags @0x70, iNative (WORD) @0x74, ParmsSize @0x82, Func @0x8C.
// Found by comparing Object.Left (static native 128) and IsInPauseScreenFlow (native, 0).
constexpr std::size_t kFunctionNativeIndex = 0x74u;

constexpr std::size_t kNameEntryPacked = 0x08u;  // (index << 1) | isWide
constexpr std::size_t kNameEntryText = 0x10u;
constexpr std::size_t kObjectIndex = 0x04u;

// Infusion choice screen: the searched container holds the 3 choices (XLootDropItemDefinition*) at
// +0x740.
constexpr std::size_t kContainerChoices = 0x740u;

// Gear given to the new pawn: virtual, __thiscall(controller, 1, 4).
constexpr std::size_t kGearApplySlot = 0xA0u / 4u;
// Read by the upgrade loop (XWeaponModItem's weapon list: none = nothing to do). 0xE4 in the 2022
// build, 0xFC in the Legacy one: this is the larger.
constexpr std::size_t kUpgradeWeaponList = 0xFCu;

// UObject::LoadPackage flags of the game's own call.
constexpr std::uint32_t kLoadPackageFlags = 0x4082u;

// Sizes of the vending machines' UnrealScript structs (read from the reflection).
constexpr std::size_t kSizeofVendingMachineItem = 0x0Cu;  // LootItem, ItemCost, ItemsAvailable
constexpr std::size_t kSizeofAvailableItemInfo = 0x38u;   // ..., AvailableStacksRemaining @0x34

// XItemDatabase.ItemLookupTable: one XItemCompositeData per item (599), indexed by ItemLookupID.
// Vending machines copy name, description and price from it whenever their screen opens.
constexpr std::size_t kSizeofItemCompositeData = 0x5Cu;
constexpr std::size_t kCompositeItemClass = 0x04u;          // UClass*
constexpr std::size_t kCompositeItemName = 0x10u;           // FString
constexpr std::size_t kCompositeItemDescription = 0x28u;    // FString
constexpr std::size_t kCompositeItemValue = 0x34u;          // int32, base price
constexpr std::size_t kCompositeAtlassedIconIndex = 0x38u;  // int32: index in XItemDatabase.AtlassedIcons

// XItemDatabase.AtlassedIcons: { AtlasTexture (Texture2D*), Left, Top, Width, Height }.
// The UI shows "img://" + texture, cut to this rectangle.
constexpr std::size_t kSizeofAtlassedTexture2D = 0x14u;

// UTexture2D::UpdateResource = vtable slot 39 (GPU upload): the only virtual call of
// TextureRenderTarget2D's initialization, confirmed for Texture2D.
constexpr int kTextureUpdateResourceSlot = 39;

// FMalloc vtable: +0x08 Malloc(Count, Alignment), +0x10 Free(Ptr).
constexpr std::size_t kMallocSlotMalloc = 0x08u;
constexpr std::size_t kMallocSlotFree = 0x10u;

// XMainMenu: the screen flow output of the account screen.
constexpr int kMainMenuAccountLink = 5;

// Arguments of rvaUtilityTwoKClicked: SSO login when `kind` is 0; the function frees the text.
struct UtilityClickArgs {
    std::uint32_t first;
    std::int32_t kind;
    void* textData;
    std::int32_t textNum;
    std::int32_t textMax;
};
static_assert(sizeof(UtilityClickArgs) == 0x14, "ret 0x14");

// XClikButtonHintsContainer: SetHints(const TArray<entries>*, context), __thiscall, after
// bForceUpdateOfNextButtonHints (as Legacy 0xA2BF95 does).
constexpr std::size_t kHintsContainerSetSlot = 0xD8u / 4u;

// XTwoKAccountMenu: rows of its list, and the wait window's ID (WaitSSOLinkModalID).
constexpr int kAccountRowAddress = 0;
constexpr int kAccountRowPassword = 1;
constexpr int kAccountRowConnect = 2;
constexpr int kAccountRowCreate = 3;
constexpr std::size_t kAccountWaitModalId = 0x220u;
// Legacy: XTwoKCreateAccountMenu.WaitSSOCreateAndLinkModalID, and the modal types of the wait
// window and of the error/success windows.
constexpr std::size_t kFormWaitModalId = 0x214u;
constexpr std::uint8_t kWaitModalType = 8;
constexpr std::uint8_t kMessageModalType = 3;

constexpr std::size_t kObjectOuter = 0x14u;
constexpr std::size_t kObjectName = 0x18u;  // FName.Index
constexpr std::size_t kObjectClass = 0x20u;
constexpr std::size_t kObjectArchetype = 0x24u;
constexpr std::size_t kFieldNext = 0x28u;
constexpr std::size_t kStructSuper = 0x34u;
constexpr std::size_t kStructChildren = 0x38u;
constexpr std::size_t kPropertyOffset = 0x48u;
constexpr std::size_t kBoolPropertyMask = 0x58u;

}  // namespace bsap::build
