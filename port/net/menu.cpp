// port/net (port/docs/netcode.md, "Playing"): a network page in the game's frontend. The main menu gets
// "Multiplayer" with a BETA tag (between options and quit); its page takes a server's address and a name, and joins in the
// background (NetMenu_Join, NetMenu_Poll: the menu runs on meanwhile). Once the server welcomes us the network game is
// set up as the command line's --connect does, and the frontend boots it as it boots a level (Booting_Map_2), with
// the game's own network start filling in the session (Start_NetworkGame). The page is one of the frontend's
// unused ones (13); the game draws it, this file takes its input (gPortFrontendInput) and writes its labels. The
// address and the name are kept in gta2_registry.ini, beside the game's own network settings. The page also links to
// the GTA MP Discord, where players meet, and says network play is a work in progress.
#include "net_main.hpp"
#include "port/src/menu.hpp"
#include "port/src/net_hooks.hpp"
#include "port/src/options_menu.hpp"
#include "port/src/prompts.hpp"
#include "port/src/settings.hpp"
#include "Source/Draw.hpp"
#include "Source/Frontend.hpp"
#include "Source/SoundObject.hpp"
#include "Source/winmain.hpp"
#include <SDL3/SDL.h>
#include <ctype.h>
#include <dinput.h>
#include <string>
#include <string.h>
#include <vector>
#if defined(SDL_PLATFORM_ANDROID)
#include "port/src/touch_controls.hpp"
SDL_Window* port_MainSDLWindow();
#endif

EXTERN_GLOBAL(HINSTANCE, gHInstance);
void port_DrawPicture(s32 slot, s32 width, s32 height, const u32* pRgba, const f32* pXyuv, const u32* pColours, s32 count, bool nearest);
unsigned short port_TypedChar(int dik); // compat/src/dinput.cpp: the character a key's last press typed, with shift
int port_KeyLetter(int dik); // compat/src/dinput.cpp: the letter a key has in the keyboard's layout, 0 for none
EXTERN_GLOBAL(SoundObject, snd1); // the frontend's sound: 1 up, 2 down, 5 enter, 6 back, 7 a key, 8 a deletion

namespace
{
const u16 kPage = MENUPAGE_13; // 12 is the options's (port/src/options_menu.cpp)
const u16 kNoTarget = 268; // an ENTERABLE option's target the game does nothing for (UpdatePageFromUserInput)
// The status's lines in the small font, under the options down to Discord's line: room for the longest, a refusal
// naming two builds or no answer from a long address
const int kStatusLines = 10;
const s16 kStatusY = 375;
const s32 kStatusBottom = 452;
const int kWarning = kStatusLines; // the element after the status's lines
const char* const kDiscordUrl = "https://discord.gg/BTdbHvQWsd";
const char* const kDiscordText = "Play with us on Discord";
// Discord's line at the bottom, left of the Rockstar logo, in the small font: its key, then its text
const f32 kDiscordX = 300;
const s16 kDiscordY = 456;
enum
{
    kAddress,
    kName,
    kJoin,
    kDiscord,
    kOptions
};

std::string gAddress = "37.120.165.27", gName, gStatus; // the address: the last one joined, the public server the first time
int gEditing = -1; // the field being typed into (kAddress, kName), or -1
std::string gBefore; // the field as it was: Esc gives it back
bool gJoining;
unsigned gBlink;
char gPrevKeys[256];

const char* const kSettings = "SOFTWARE\\DMA Design Ltd\\GTA2\\Network";

std::string Load(const char* name)
{
    HKEY key;
    char text[64] = {};
    DWORD size = sizeof(text) - 1;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, kSettings, 0, KEY_ALL_ACCESS, &key) != ERROR_SUCCESS)
    {
        return "";
    }
    if (RegQueryValueExA(key, name, 0, 0, (LPBYTE)text, &size) != ERROR_SUCCESS)
    {
        text[0] = 0;
    }
    RegCloseKey(key);
    return text;
}

void Save()
{
    HKEY key;
    DWORD disposition;
    if (RegCreateKeyExA(HKEY_LOCAL_MACHINE, kSettings, 0, 0, 0, KEY_ALL_ACCESS, 0, &key, &disposition) != ERROR_SUCCESS)
    {
        return;
    }
    RegSetValueExA(key, "ServerAddress", 0, REG_SZ, (const BYTE*)gAddress.c_str(), (DWORD)gAddress.size() + 1);
    RegSetValueExA(key, "PlayerName", 0, REG_SZ, (const BYTE*)gName.c_str(), (DWORD)gName.size() + 1); // the game's own
    RegCloseKey(key);
}

// Into one of the frontend's 50-character labels. By hand, not with the C library's wide functions or
// strings: the game's wchar_t is 2 bytes (-fshort-wchar), the library's 4
void SetText(wchar_t* out, const std::string& text)
{
    size_t n = 0;
    for (; n < text.size() && n < 49; n++)
    {
        out[n] = (wchar_t)(unsigned char)toupper((unsigned char)text[n]);
    }
    out[n] = 0;
}

// The status in lines that fit right of the picture, left of the Rockstar logo near the bottom and above Discord's line,
// a word wider than a line (an address) cut where it stops fitting; what doesn't fit is left out
std::vector<std::string> StatusLines(const std::string& text, u16 font)
{
    auto width = [font](const std::string& line) {
        wchar_t wide[50];
        SetText(wide, line);
        return Frontend::GetMaxTextWidth(wide, font);
    };
    std::vector<std::string> lines(1);
    const s32 height = GetLineSpacingFromFontType(font);
    size_t at = 0;
    std::string word;
    while (at < text.size() || !word.empty())
    {
        if (word.empty())
        {
            const size_t space = text.find(' ', at);
            word = text.substr(at, space == std::string::npos ? std::string::npos : space - at);
            at = space == std::string::npos ? text.size() : space + 1;
            continue;
        }
        const s32 y = kStatusY + (s32)(lines.size() - 1) * height;
        const s32 room = y + height > 400 ? 250 : 330; // the logo: x 560 and on, from y 400
        const std::string longer = lines.back().empty() ? word : lines.back() + " " + word;
        if (width(longer) <= room)
        {
            lines.back() = longer;
            word.clear();
        }
        else if (lines.back().empty())
        {
            size_t n = word.size() - 1;
            while (n > 1 && width(word.substr(0, n)) > room)
            {
                n--;
            }
            lines.back() = word.substr(0, n);
            word.erase(0, n);
        }
        else if ((int)lines.size() < kStatusLines && y + 2 * height <= kStatusBottom)
        {
            lines.push_back("");
        }
        else
        {
            break;
        }
    }
    return lines;
}

// The character a key types into an address or a name, uppercase as the frontend's fonts draw them: the keyboard
// layout's (the game's own keyboard table has no shift), the keypad's where the layout gives none
char KeyChar(int key)
{
    const unsigned short typed = port_TypedChar(key);
    if (typed && typed < 128)
    {
        return (char)toupper(typed);
    }
    if (key >= DIK_NUMPAD7 && key <= DIK_NUMPAD9)
    {
        return (char)('7' + key - DIK_NUMPAD7);
    }
    if (key >= DIK_NUMPAD4 && key <= DIK_NUMPAD6)
    {
        return (char)('4' + key - DIK_NUMPAD4);
    }
    if (key >= DIK_NUMPAD1 && key <= DIK_NUMPAD3)
    {
        return (char)('1' + key - DIK_NUMPAD1);
    }
    return key == DIK_NUMPAD0 ? '0' : key == DIK_DECIMAL ? '.' : 0;
}

std::string& Field(int f)
{
    return f == kAddress ? gAddress : gName;
}

// The pad's typing, as the player name's (PortOptionsMenu::UpdateNameEntry): up and down change the last character,
// right adds one, left (and X) removes one
void PadKey(int k, std::string& text, size_t maxLength)
{
    const std::string set = gEditing == kAddress ? "0123456789.:ABCDEFGHIJKLMNOPQRSTUVWXYZ-" : "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_";
    if (k == DIK_LEFT || k == DIK_DELETE)
    {
        if (!text.empty())
        {
            text.erase(text.size() - 1);
            snd1.mObjectType = 8;
        }
        return;
    }
    if (text.empty() || (k == DIK_RIGHT && text.size() < maxLength))
    {
        text += text.empty() ? set[0] : text.back();
    }
    else if (k == DIK_UP || k == DIK_DOWN)
    {
        const size_t at = set.find(text.back());
        const size_t n = set.size();
        text.back() = set[at == std::string::npos ? 0 : (at + (k == DIK_UP ? 1 : n - 1)) % n];
    }
    snd1.mObjectType = 7;
}

// Whether c can go in the field being typed into: what its font has a width for
bool Allowed(char c)
{
    const bool common = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
    return common || (gEditing == kAddress ? c == '.' || c == ':' : c == '_');
}

// The system's clipboard with the platform's shortcut (Ctrl, Cmd on macOS, held as the game's keys) and the C and V of
// the keyboard's layout: copy, or paste its first word as typed, the characters the field can't take left out. False
// for another key
bool Clipboard(int k, std::string& text, size_t maxLength)
{
#if defined(SDL_PLATFORM_APPLE)
    const int letter = (gPrevKeys[DIK_LWIN] | gPrevKeys[DIK_RWIN]) & 0x80 ? port_KeyLetter(k) : 0;
#else
    const int letter = (gPrevKeys[DIK_LCONTROL] | gPrevKeys[DIK_RCONTROL]) & 0x80 ? port_KeyLetter(k) : 0;
#endif
    if (letter == 'C')
    {
        SDL_SetClipboardText(text.c_str());
    }
    char* clip = letter == 'V' ? SDL_GetClipboardText() : NULL;
    const char* p = clip;
    while (p && isspace((unsigned char)*p))
    {
        p++;
    }
    for (; p && *p && !isspace((unsigned char)*p) && text.size() < maxLength; p++)
    {
        const char c = (char)toupper((unsigned char)*p);
        text += Allowed(c) ? std::string(1, c) : "";
    }
    snd1.mObjectType = clip && *clip ? 7 : snd1.mObjectType;
    SDL_free(clip);
    return letter == 'C' || letter == 'V';
}

// A key pressed this frame into the field being typed into; Enter keeps it, Esc gives back what it was
void Type(const bool* pressed)
{
    std::string& text = Field(gEditing);
    const size_t maxLength = gEditing == kAddress ? 40 : 15;
    for (int k = 0; k < 256; k++)
    {
        if (!pressed[k])
        {
            continue;
        }
        if (PortMenu::PadMode() && (k == DIK_UP || k == DIK_DOWN || k == DIK_LEFT || k == DIK_RIGHT || k == DIK_DELETE))
        {
            PadKey(k, text, maxLength);
            continue;
        }
        if (k == DIK_RETURN || k == DIK_NUMPADENTER)
        {
            gEditing = -1;
            Save();
            snd1.mObjectType = 5;
            return;
        }
        if (k == DIK_ESCAPE)
        {
            text = gBefore;
            gEditing = -1;
            snd1.mObjectType = 6;
            return;
        }
        if (k == DIK_BACK)
        {
            if (!text.empty())
            {
                text.erase(text.size() - 1);
                snd1.mObjectType = 8;
            }
            continue;
        }
        if (Clipboard(k, text, maxLength))
        {
            continue;
        }
        // The name entry drops what its font has no width for
        const char c = KeyChar(k);
        if (Allowed(c) && text.size() < maxLength)
        {
            text += c;
            snd1.mObjectType = 7;
        }
    }
}

// The page's labels for this frame: the fields' text (and the cursor where one is typed into), the join's state
void Refresh(Frontend* pFrontend)
{
    MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    ++gBlink; // the cursor's (DrawField)
    SetText(page.mOptionsArray[kAddress].mOptionNameStr, "Address");
    SetText(page.mOptionsArray[kName].mOptionNameStr, "Name");
    SetText(page.mOptionsArray[kJoin].mOptionNameStr, gJoining ? "Connecting..." : "Join game");
    page.mOptionsArray[kDiscord].mOptionNameStr[0] = 0; // the selected font is the normal one's size: drawn by DrawPage
    std::string status = gStatus;
    for (char& c : status)
    {
        c = c == '-' ? ' ' : c; // the small font has no '-' (as the start menu's version)
    }
    const bool hints = gEditing >= 0 && PortMenu::PadMode(); // in the status's place (DrawPadHints)
    const std::vector<std::string> lines = StatusLines(hints ? "" : status, page.mElementsArray[0].mFontType);
    for (int i = 0; i < kStatusLines; i++)
    {
        SetText(page.mElementsArray[i].mElementNameStr, i < (int)lines.size() ? lines[i] : "");
    }
}

// The server welcomed us: the game's network start (as -N does before the frontend), then the frontend boots it
void StartGame(Frontend* pFrontend)
{
    bStartNetworkGame = 1;
    if (!Start_NetworkGame(gHInstance))
    {
        bStartNetworkGame = 0;
        NetMenu_Cancel();
        gStatus = "the network game didn't start";
        return;
    }
    pFrontend->mMenuScreen = RedBar_16;
    pFrontend->mState = FrontendState::Booting_Map_2;
}

void Setup(Frontend* pFrontend)
{
    // The main menu: "Multiplayer" after options, quit moved down a line
    MenuPage& main = pFrontend->mMenuPagesArray[MENUPAGE_START_MENU];
    main.mOptionsArray[3] = main.mOptionsArray[2];
    main.mOptionsArray[3].mYPos += 20;
    main.mOptionStates[3] = main.mOptionStates[2];
    MenuItem& item = main.mOptionsArray[2];
    const wchar_t* pName = PortSettings::Translate(L"MULTIPLAYER");
    size_t n = 0;
    for (; pName[n] && n < 49; n++)
    {
        item.mOptionNameStr[n] = pName[n];
    }
    item.mOptionNameStr[n] = 0;
    item.mMenuPageTarget = kPage;
    main.mNumberOfOptions = 4;
    // BETA after it, as the build without network play has SOON (port/src/options_menu.cpp)
    MenuElement& beta = main.mElementsArray[main.mNumberOfElements++];
    beta.mElementType = STRING_TEXT_1;
    SetText(beta.mElementNameStr, "Beta");
    beta.mXpos = item.mXPos + Frontend::GetMaxTextWidth(item.mOptionNameStr, pFrontend->mNormalFont) + 10;
    beta.mYpos = item.mYPos + 3;
    beta.mIsItDisplayed = 1;
    beta.mFontType = gFrontendFont7;
    beta.mFontPalette = 15; // the small font's yellow

    MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    page.mNumberOfOptions = kOptions;
    // Where the main menu's and the play page's are: right of the picture, on the black
    // The address and the name have their value in a box under them (DrawField)
    const s16 ys[kOptions] = {240, 290, 345, kDiscordY};
    for (int i = 0; i < kOptions; i++)
    {
        page.mOptionsArray[i].mOptionType = ENTERABLE_1;
        page.mOptionsArray[i].mXPos = 300;
        page.mOptionsArray[i].mYPos = ys[i];
        page.mOptionsArray[i].mMenuPageTarget = kNoTarget;
    }
    page.mCurrentOptionIdx = kJoin;
    page.mDefaultOptionIdx = kJoin;
    page.mNumberOfElements = kStatusLines + 1;
    for (int i = 0; i < kStatusLines; i++)
    {
        MenuElement& status = page.mElementsArray[i];
        status.mElementType = STRING_TEXT_1;
        status.mXpos = 300;
        status.mYpos = (s16)(kStatusY + i * GetLineSpacingFromFontType(gFrontendFont7));
        status.mFontType = gFrontendFont7;
        status.mFontPalette = 0xFFFF;
    }
    MenuElement& warning = page.mElementsArray[kWarning];
    warning.mElementType = STRING_TEXT_1;
    warning.mXpos = 300;
    warning.mYpos = 215;
    warning.mFontType = gFrontendFont7;
    warning.mFontPalette = 15; // the small font's yellow
    SetText(warning.mElementNameStr, "Network play is a work in progress");
    static bool loaded;
    if (!loaded)
    {
        loaded = true;
        const std::string address = Load("ServerAddress");
        gAddress = address.empty() ? gAddress : address;
        gName = NetMenu_DefaultName().empty() ? Load("PlayerName") : NetMenu_DefaultName(); // --name, else the saved one
    }
    gName = gName.empty() ? "PLAYER" : gName;
    for (char& c : gName)
    {
        c = (char)toupper((unsigned char)c);
    }
    Refresh(pFrontend);
}

// Discord's line: its key's size, where its text starts and the box the pointer selects it in
struct DiscordLine
{
    f32 mKeySize;
    f32 mTextX;
    f32 mRight;
    f32 mMiddle;
    wchar_t mText[50];
};

DiscordLine Discord()
{
    DiscordLine line;
    SetText(line.mText, kDiscordText);
    line.mKeySize = PortPrompts::Available() ? PortPrompts::Size(10) : 0;
    line.mTextX = kDiscordX + (line.mKeySize > 0 ? PortPrompts::Width(PortPrompts::kDiscord, line.mKeySize) + 5 : 0);
    line.mRight = line.mTextX + Frontend::GetMaxTextWidth(line.mText, gFrontendFont7);
    line.mMiddle = kDiscordY + 8.0f; // the small font's letters: from 4 to 12 under its y
    return line;
}

// A field's box under its label, right of the picture to the frame's edge; its value in the normal font, whose
// letters are 6 to 17 under its y, in the middle
struct FieldBox
{
    s32 mTextX;
    s32 mTextY;
    f32 mLeft;
    f32 mTop;
    f32 mRight;
    f32 mBottom;
};

FieldBox Box(Frontend* pFrontend, int field)
{
    const MenuItem& label = pFrontend->mMenuPagesArray[kPage].mOptionsArray[field];
    FieldBox box;
    box.mTextX = label.mXPos + 3;
    box.mTextY = label.mYPos + 21;
    box.mLeft = label.mXPos - 4.0f;
    box.mTop = label.mYPos + 22.0f;
    box.mRight = 630;
    box.mBottom = label.mYPos + 43.0f;
#if defined(SDL_PLATFORM_ANDROID)
    box.mRight = SDL_min(box.mRight, PortTouch::MenuButtonsLeft() - 6.0f); // clear of the touch controls' OK and BACK
    // The on-screen keyboard covers the frame's lower half: the field typed into shows above the logo
    if (field == gEditing && SDL_ScreenKeyboardShown(port_MainSDLWindow()))
    {
        box.mTextY = 15;
        box.mTop = 16.0f;
        box.mBottom = 37.0f;
    }
#endif
    return box;
}

// Pointing in a box selects its option, a click enters it, as the other options (OriginalPageMouse)
void PointerSelects(Frontend* pFrontend, MenuPage& page, u16 option, f32 left, f32 top, f32 right, f32 bottom)
{
    f32 x;
    f32 y;
    bool clicked;
    if (!PortOptionsMenu::PagePointer(&x, &y, &clicked) || x < left || x >= right || y < top || y >= bottom)
    {
        return;
    }
    if (page.mCurrentOptionIdx != option)
    {
        snd1.mObjectType = option < page.mCurrentOptionIdx ? 1 : 2;
        page.mCurrentOptionIdx = option;
    }
    pFrontend->mReturnPressed = pFrontend->mReturnPressed || clicked;
}

// The picture beside the main menu (UpdateMenuScreen knows three options) and beside ours: the options' one
void Screen(Frontend* pFrontend)
{
    const u16 option = pFrontend->mMenuPagesArray[MENUPAGE_START_MENU].mCurrentOptionIdx;
    if (pFrontend->mCurrentPageIdx == kPage || (pFrontend->mCurrentPageIdx == MENUPAGE_START_MENU && option == 2))
    {
        pFrontend->mMenuScreen = Options_0;
    }
    else if (pFrontend->mCurrentPageIdx == MENUPAGE_START_MENU && option == 3)
    {
        pFrontend->mMenuScreen = Quit_2;
    }
}

bool Input(Frontend* pFrontend)
{
    if (pFrontend->mCurrentPageIdx == MENUPAGE_START_MENU)
    {
        if (pFrontend->mMenuPagesArray[MENUPAGE_START_MENU].mCurrentOptionIdx == 2 && pFrontend->mReturnPressed)
        {
            pFrontend->ChangeMenuPage(kPage);
            pFrontend->mMenuPagesArray[kPage].mCurrentOptionIdx = gAddress.empty() ? kAddress : kJoin;
            snd1.mObjectType = 5;
            return true;
        }
        return false;
    }
    if (pFrontend->mCurrentPageIdx != kPage)
    {
        return false;
    }
    bool pressed[256];
    for (int k = 0; k < 256; k++)
    {
        const bool down = (pFrontend->mKeys[k] & 0x80) != 0;
        pressed[k] = down && !(gPrevKeys[k] & 0x80);
        gPrevKeys[k] = pFrontend->mKeys[k];
    }
    MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    if (!gJoining && gEditing < 0)
    {
        const DiscordLine line = Discord();
        PointerSelects(pFrontend, page, kDiscord, kDiscordX - 4, line.mMiddle - 10, line.mRight + 4, line.mMiddle + 10);
        for (int f = kAddress; f <= kName; f++)
        {
            const FieldBox box = Box(pFrontend, f);
            PointerSelects(pFrontend, page, (u16)f, box.mLeft, page.mOptionsArray[f].mYPos, box.mRight, box.mBottom);
        }
    }
    bool handled = true;
    if (gJoining)
    {
        std::string error;
        const int result = NetMenu_Poll(&error);
        if (result > 0)
        {
            gJoining = false;
            gStatus = "";
            StartGame(pFrontend);
        }
        else if (result < 0)
        {
            gJoining = false;
            gStatus = error;
        }
        else if (pFrontend->mEscapePressed)
        {
            NetMenu_Cancel();
            gJoining = false;
            gStatus = "cancelled";
            snd1.mObjectType = 6;
        }
    }
    else if (gEditing >= 0)
    {
        Type(pressed);
    }
    else if (pFrontend->mReturnPressed)
    {
        const u16 option = page.mCurrentOptionIdx;
        if (option == kAddress || option == kName)
        {
            gEditing = option;
            gBefore = Field(option);
        }
        else if (option == kDiscord)
        {
            SDL_Log("Network page: opening %s", kDiscordUrl);
            gStatus = SDL_OpenURL(kDiscordUrl) ? "opening discord in your browser" : "couldn't open a browser";
        }
        else if (gAddress.empty() || gName.empty())
        {
            gStatus = gAddress.empty() ? "type the server's address" : "type a name";
        }
        else
        {
            std::string error;
            Save();
            gJoining = NetMenu_Join(gAddress, gName, &error);
            gStatus = gJoining ? "" : error;
        }
        snd1.mObjectType = 5;
    }
    else if (pFrontend->mEscapePressed)
    {
        pFrontend->ChangeMenuPage(MENUPAGE_START_MENU);
        snd1.mObjectType = 6;
    }
    else
    {
        handled = false; // up and down: the game's
    }
    Refresh(pFrontend);
    return handled;
}
void Rect(f32 left, f32 top, f32 right, f32 bottom, u32 rgb)
{
    const f32 xyuv[24] = {left, top, 0, 0, right, top, 0, 0, right, bottom, 0, 0, left, top, 0, 0, right, bottom, 0, 0, left, bottom, 0, 0};
    const u32 rgba = ((rgb >> 16) & 0xFF) | (rgb & 0xFF00) | ((rgb & 0xFF) << 16) | 0xFF000000u;
    const u32 colours[6] = {rgba, rgba, rgba, rgba, rgba, rgba};
    port_DrawPicture(-1, 0, 0, NULL, xyuv, colours, 6, true);
}

// A field's value, its end where it's too long, with the cursor while it's typed into; in its box
void DrawField(Frontend* pFrontend, int field)
{
    const FieldBox box = Box(pFrontend, field);
    const bool selected = pFrontend->mMenuPagesArray[kPage].mCurrentOptionIdx == field;
    // Its edge brighter when chosen, white while typed into
    Rect(box.mLeft, box.mTop, box.mRight, box.mBottom, gEditing == field ? 0xFFFFFF : selected ? 0xA0A0A0 : 0x686868);
    Rect(box.mLeft + 1, box.mTop + 1, box.mRight - 1, box.mBottom - 1, 0x141414);
    const std::string cursor = gEditing == field && (gBlink / 8) % 2 ? "_" : "";
    std::string text = Field(field);
    wchar_t wide[50];
    SetText(wide, text + cursor);
    const s32 room = (s32)box.mRight - 4 - box.mTextX;
    const u16 font = pFrontend->mNormalFont;
    while (text.size() > 1 && Frontend::GetMaxTextWidth(wide, font) > room)
    {
        text.erase(0, 1);
        SetText(wide, ".." + text + cursor);
    }
    DrawStringDefaultPalette(wide, box.mTextX, box.mTextY, font, 1);
}

// The pad's typing keys, in the status's place while a field is typed into with it
void DrawPadHints()
{
    if (gEditing < 0 || !PortMenu::PadMode())
    {
        return;
    }
    // The small font draws ':' as ';'
    wchar_t wide[50];
    SetText(wide, "Up and down  change the letter");
    DrawStringDefaultPalette(wide, 300, kStatusY, gFrontendFont7, 1);
    SetText(wide, "Right  next letter    left  erase");
    DrawStringDefaultPalette(wide, 300, kStatusY + 15, gFrontendFont7, 1);
    f32 x = 300;
    const struct
    {
        PortPrompts::Glyph mGlyph;
        const char* mText;
        const char* mKey;
    } kKeys[2] = {{PortPrompts::kPadSouth, "Keep", "A  keep"}, {PortPrompts::kPadEast, "Cancel", "B  cancel"}};
    for (const auto& key : kKeys)
    {
        const bool glyphs = PortPrompts::Available();
        if (glyphs)
        {
            const f32 size = PortPrompts::Size(16);
            PortPrompts::Draw(key.mGlyph, x, kStatusY + 30 + 8.0f, size, 0xFFFFFF, false);
            x += PortPrompts::Width(key.mGlyph, size) + 5;
        }
        SetText(wide, glyphs ? key.mText : key.mKey);
        DrawStringDefaultPalette(wide, (s32)x, kStatusY + 30, gFrontendFont7, 1);
        x += Frontend::GetMaxTextWidth(wide, gFrontendFont7) + 16;
    }
}

// Over the page the game drew: the fields' values, and Discord's line, red when chosen as the selected options
void DrawPage(Frontend* pFrontend)
{
    if (pFrontend->mCurrentPageIdx != kPage)
    {
        return;
    }
    DrawField(pFrontend, kAddress);
    DrawField(pFrontend, kName);
    DrawPadHints();
    DiscordLine line = Discord();
    if (line.mKeySize > 0)
    {
        PortPrompts::Draw(PortPrompts::kDiscord, kDiscordX, line.mMiddle, line.mKeySize, 0xFFFFFF, false);
    }
    if (pFrontend->mMenuPagesArray[kPage].mCurrentOptionIdx == kDiscord)
    {
        DrawString(line.mText, (s32)line.mTextX, kDiscordY, gFrontendFont7, 1, palette_types_enum::font_remaps_8, 10, 0, 0);
    }
    else
    {
        DrawStringDefaultPalette(line.mText, (s32)line.mTextX, kDiscordY, gFrontendFont7, 1);
    }
}
} // namespace

void NetMenu_SetStatus(const std::string& status)
{
    gStatus = status;
}

bool NetMenu_Typing()
{
    return gEditing >= 0;
}

int NetMenu_Page()
{
    return kPage;
}

void NetMenu_Install()
{
    // The netcode packages' hooks (net_hooks.hpp's gPortFrontend*), which hand the frontend over as a handle
    static constexpr auto frontend = [](reg2client::FrontendPtr f) { return static_cast<Frontend*>(f.Object()); };
    reg2client::gPortFrontendSetup = [](reg2client::FrontendPtr f) { Setup(frontend(f)); };
    reg2client::gPortFrontendInput = [](reg2client::FrontendPtr f) { return Input(frontend(f)); };
    reg2client::gPortFrontendDraw = [](reg2client::FrontendPtr f) { DrawPage(frontend(f)); };
    reg2client::gPortFrontendScreen = [](reg2client::FrontendPtr f) { Screen(frontend(f)); };
}
