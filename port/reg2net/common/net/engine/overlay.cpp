// port/net engine (port/docs/netcode.md, "Playing"): what a client shows over the frame: the connection's status (the ping,
// an outage), the round's panel (warmup, countdown, results, votes) and announcements.
#include "internal.hpp"
#include "dev/dev.hpp"
#include <algorithm>
#include <ctype.h>
#include <chrono>
#include "reg2client/game.hpp"
using namespace reg2client;

namespace
{
const size_t kLine = net::engine::OverlayLine::capacity(); // a line's characters and its end
typedef wchar_t WideLine[kLine];

// The corner holds the round's line, GTA2_NET_STATS's and the ping's
wchar_t gStatusCorner[256], gStatusCentre[64];
wchar_t gBanner[64];
int gWarning; // SetNetWarning's level

void Widen(const char* text, wchar_t* out, size_t size)
{
    size_t n = 0;
    for (; text[n] && n + 1 < size; n++)
    {
        out[n] = (wchar_t)(unsigned char)text[n];
    }
    out[n] = 0;
}

wchar_t gAnnouncement[128];
long long gAnnouncementUntilMs;
WideLine gPanel[net::engine::PanelLines::capacity()]; // SetNetPanel's lines, widened
size_t gPanelCount;
struct ChatLine
{
    WideLine text;
    long long untilMs;
};
ChatLine gChatLines[net::engine::kChatLines]; // AddChatLine's, the oldest first
size_t gChatCount;
long long NowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

// Over the frame for 4 s, as the netcode's other lines: the game's own message line is in the HUD, which the rollback
// restores to before the message (it showed for a frame)
void net::engine::ShowHudMessage(const char* text)
{
    Widen(text, gAnnouncement, sizeof(gAnnouncement) / sizeof(gAnnouncement[0]));
    gAnnouncementUntilMs = NowMs() + 4000;
}

void net::engine::AddChatLine(const char* line)
{
    if (gChatCount == kChatLines)
    {
        std::copy(gChatLines + 1, gChatLines + kChatLines, gChatLines);
        gChatCount--;
    }
    ChatLine& chat = gChatLines[gChatCount++];
    Widen(line, chat.text, kLine);
    chat.untilMs = NowMs() + 10000;
}

void net::engine::SetNetPanel(const PanelLines& lines)
{
    gPanelCount = lines.size();
    for (size_t i = 0; i < lines.size(); i++)
    {
        Widen(lines[i].c_str(), gPanel[i], kLine);
    }
}

void net::engine::SetNetBanner(const char* text)
{
    Widen(text, gBanner, sizeof(gBanner) / sizeof(gBanner[0]));
    for (wchar_t& c : gBanner)
    {
        c = (wchar_t)toupper(c & 0xFF); // the message font has capitals only
    }
}

void net::engine::SetNetStatus(const char* corner, const char* centre)
{
    Widen(corner, gStatusCorner, sizeof(gStatusCorner) / sizeof(gStatusCorner[0]));
    Widen(centre, gStatusCentre, sizeof(gStatusCentre) / sizeof(gStatusCentre[0]));
}

void net::engine::SetNetWarning(int level)
{
    gWarning = level;
}

namespace
{
// reg2client: back from the widened text, which was widened from ASCII, up to <end> (or its 0)
void Narrow(const wchar_t* text, const wchar_t* end, net::engine::OverlayLine& out)
{
    char line[kLine];
    size_t n = 0;
    for (; text < end && *text && n + 1 < kLine; text++)
    {
        line[n++] = (char)(*text & 0xFF);
    }
    line[n] = 0;
    out.Set(line);
}

void Narrow(const wchar_t* text, net::engine::OverlayLine& out)
{
    Narrow(text, text + kLine, out);
}
} // namespace

void net::engine::ReadOverlay(OverlayText& out)
{
    out.corner.clear();
    for (const wchar_t* start = gStatusCorner; *start && !out.corner.full();)
    {
        const wchar_t* end = start;
        while (*end && *end != '\n')
        {
            end++;
        }
        Narrow(start, end, out.corner.emplace_back());
        start = *end ? end + 1 : end;
    }
    out.panel.clear();
    for (size_t i = 0; i < gPanelCount; i++)
    {
        Narrow(gPanel[i], out.panel.emplace_back());
    }
    out.chat.clear();
    const long long nowMs = NowMs();
    for (size_t i = 0; i < gChatCount; i++)
    {
        if (gChatLines[i].untilMs > nowMs)
        {
            Narrow(gChatLines[i].text, out.chat.emplace_back());
        }
    }
    Narrow(gStatusCentre, out.centre);
    Narrow(gBanner, out.banner);
    out.announcement.Clear();
    if (gAnnouncement[0] && nowMs < gAnnouncementUntilMs && !MenuOpen())
    {
        Narrow(gAnnouncement, out.announcement);
    }
    out.warning = gWarning;
}

namespace
{
// The bad connection icon on the line at <y>, right-aligned to <right>: the game's lightning bolt (a power-up's) and a
// word in the text font, "LAG" yellow, "NO SIGNAL" red and blinking
void DrawWarning(s32 right, s32 y)
{
    const long long blink = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() % 800;
    if (!gWarning || (gWarning >= 2 && blink >= 500))
    {
        return;
    }
    const s16 kBolt = 150; // a user sprite, 20x30
    const s32 kBoltWidth = 15; // drawn at 3/4
    const s32 kFontYellow = 7, kFontRed = 5; // font remaps
    const Fix16 x = Fix16(right - kBoltWidth / 2), top = Fix16(y + 12);
    const s32 sprites = palette_types_enum::sprites_2, remaps = palette_types_enum::font_remaps_8;
    DrawFigure(sprite_types_enum::user_6, kBolt, UI_X(x), UI_Y(top), Ang16(0), gViewCamera->mUiScale * 3 / 4, sprites, 0, 0, 0, false);
    wchar_t text[16];
    Widen(gWarning >= 2 ? "NO SIGNAL" : "LAG", text, sizeof(text) / sizeof(text[0]));
    const s32 textRight = right - kBoltWidth - 4;
    DrawStringScaledPalette(text, textRight - FrontendView::GetMaxTextWidth(text, gStyleTextFont), y, gStyleTextFont, remaps,
                            gWarning >= 2 ? kFontRed : kFontYellow, 0, 0);
}

// <text> centred at <y>, wrapped at spaces to fit <w> less a margin; the y under it. No std::wstring, whose
// traits assume a 4-byte wchar_t (the port has -fshort-wchar)
s32 DrawCentredWrapped(const wchar_t* text, s32 w, s32 y, s32 lineHeight)
{
    wchar_t line[256] = {}; // 0-terminated; a word that doesn't fit is cut
    size_t length = 0;
    size_t lineEnd = 0; // the last fitting word's end
    for (const wchar_t* c = text;; c++)
    {
        if (*c == ' ' || !*c)
        {
            if (FrontendView::GetMaxTextWidth(line, gStyleTextFont) > w - 32 && lineEnd)
            {
                // over: draw up to the last word that fitted, start again after it
                line[lineEnd] = 0;
                DrawStringScaled(line, (w - FrontendView::GetMaxTextWidth(line, gStyleTextFont)) / 2, y, gStyleTextFont);
                y += lineHeight;
                const size_t rest = length - lineEnd - 1;
                std::copy(line + lineEnd + 1, line + length, line);
                length = rest;
                line[length] = 0;
            }
            lineEnd = length;
            if (!*c)
            {
                break;
            }
        }
        if (length + 1 < sizeof(line) / sizeof(line[0]))
        {
            line[length++] = *c;
            line[length] = 0;
        }
    }
    if (line[0])
    {
        DrawStringScaled(line, (w - FrontendView::GetMaxTextWidth(line, gStyleTextFont)) / 2, y, gStyleTextFont);
        y += lineHeight;
    }
    return y;
}
bool IsTableRow(const wchar_t* line)
{
    for (; *line; line++)
    {
        if (*line == (wchar_t)'\t')
        {
            return true;
        }
    }
    return false;
}

// A table's cells: its rows up to the panel's, its columns up to kColumns (more are left out)
const size_t kColumns = 8;
struct Row
{
    WideLine cells[kColumns]; // each 0-terminated
    size_t count;
};

// A row's cells, split at its tabs
void Cells(const wchar_t* line, Row& row)
{
    row.count = 1;
    size_t n = 0;
    for (;; line++)
    {
        wchar_t* cell = row.cells[row.count - 1];
        if (*line == (wchar_t)'\t' || !*line)
        {
            cell[n] = 0;
            if (!*line || row.count == kColumns)
            {
                break;
            }
            row.count++;
            n = 0;
        }
        else if (n + 1 < kLine)
        {
            cell[n++] = *line;
        }
    }
}

bool Numeric(const wchar_t* cell)
{
    return cell[0] == (wchar_t)'-' ? !cell[1] : cell[0] >= (wchar_t)'0' && cell[0] <= (wchar_t)'9';
}

// gPanel's rows [first, end) as a table centred in <w>: the columns as wide as their widest cell, a column of numbers
// ("-": none) under its heading right-aligned, the others left-aligned (the font is proportional: spaces can't line them
// up); the y under it
s32 DrawTable(size_t first, size_t end, s32 w, s32 y, s32 lineHeight)
{
    const s32 kGap = 24;
    static Row rows[net::engine::PanelLines::capacity()];
    const size_t count = end - first;
    s32 widths[kColumns] = {};
    size_t columns = 0;
    for (size_t r = 0; r < count; r++)
    {
        Cells(gPanel[first + r], rows[r]);
        for (size_t c = 0; c < rows[r].count; c++)
        {
            const s32 cw = FrontendView::GetMaxTextWidth(rows[r].cells[c], gStyleTextFont);
            widths[c] = cw > widths[c] ? cw : widths[c];
        }
        columns = rows[r].count > columns ? rows[r].count : columns;
    }
    bool right[kColumns]; // every cell under the first row numeric (or empty)
    std::fill(right, right + kColumns, true);
    for (size_t r = 1; r < count; r++)
    {
        for (size_t c = 0; c < rows[r].count; c++)
        {
            right[c] = right[c] && (!rows[r].cells[c][0] || Numeric(rows[r].cells[c]));
        }
    }
    s32 total = 0;
    for (size_t c = 0; c < columns; c++)
    {
        total += widths[c] + (c && widths[c] ? kGap : 0);
    }
    for (size_t r = 0; r < count; r++)
    {
        s32 x = (w - total) / 2;
        for (size_t c = 0; c < rows[r].count; c++)
        {
            const s32 cw = FrontendView::GetMaxTextWidth(rows[r].cells[c], gStyleTextFont);
            DrawStringScaled(rows[r].cells[c], right[c] ? x + widths[c] - cw : x, y, gStyleTextFont);
            x += widths[c] + (widths[c] ? kGap : 0);
        }
        y += lineHeight;
    }
    return y;
}
} // namespace

void net::engine::DrawOverlay()
{
    CameraPtr cam = gViewCamera;
    if (!cam)
    {
        return;
    }
    // In the HUD's 640x480 layout: DrawStringScaled scales it and keeps a text near an edge at the screen's edge
    const s32 w = 640, h = 480;
    // The corner's lines, right-aligned, the last one at the bottom
    s32 cornerY = h - 24;
    wchar_t* cornerEnd = gStatusCorner;
    while (*cornerEnd)
    {
        cornerEnd++;
    }
    for (wchar_t* end = cornerEnd; end > gStatusCorner; cornerY -= 16)
    {
        wchar_t* start = end;
        while (start > gStatusCorner && start[-1] != '\n')
        {
            start--;
        }
        wchar_t line[sizeof(gStatusCorner) / sizeof(gStatusCorner[0])];
        std::copy(start, end, line);
        line[end - start] = 0;
        DrawStringScaled(line, w - 8 - FrontendView::GetMaxTextWidth(line, gStyleTextFont), cornerY, gStyleTextFont);
        end = start > gStatusCorner ? start - 1 : start;
    }
    DrawWarning(w - 8, cornerY - 4);
    // The chat lines sent, left-aligned above the lines being typed (the game's, at the bottom: Hud_ChatInput)
    const long long nowMs = NowMs();
    gChatCount = (size_t)(std::remove_if(gChatLines, gChatLines + gChatCount, [nowMs](const ChatLine& c) { return c.untilMs <= nowMs; }) -
                          gChatLines);
    const s32 chatLine = GetLineSpacingFromFontType(gStyleTextFont);
    s32 chatY = h - chatLine;
    for (PlayerPtr p = gGame_0x40 ? gGame_0x40->IterateFirstPlayer() : NULL; p; p = gGame_0x40->IterateNextPlayer())
    {
        chatY -= p->mIsChatting ? chatLine : 0;
    }
    for (size_t i = gChatCount; i-- > 0; chatY -= chatLine)
    {
        DrawStringScaled(gChatLines[i].text, 8, chatY, gStyleTextFont);
    }
    // The scoreboard instead of the panel, the announcement and the banner, which it would cover
    const bool board = DrawScoreboard();
    // The panel near the top (the HUD's score and wanted level are above it), the announcement under it
    const s32 kLineHeight = 16;
    s32 panelY = 56;
    for (size_t i = 0; i < gPanelCount && !board;)
    {
        if (IsTableRow(gPanel[i]))
        {
            size_t end = i;
            while (end < gPanelCount && IsTableRow(gPanel[end]))
            {
                end++;
            }
            panelY = DrawTable(i, end, w, panelY, kLineHeight);
            i = end;
            continue;
        }
        panelY = gPanel[i][0] ? DrawCentredWrapped(gPanel[i], w, panelY, kLineHeight) : panelY + kLineHeight;
        i++;
    }
    if (gAnnouncement[0] && NowMs() < gAnnouncementUntilMs && !MenuOpen() && !board) // the pause menu would hide it
    {
        const s32 ay = !gPanelCount ? h / 4 : (panelY + 8 > h / 4 ? panelY + 8 : h / 4);
        DrawCentredWrapped(gAnnouncement, w, ay, kLineHeight);
    }
    if (gBanner[0] && !board)
    {
        const s32 bw = FrontendView::GetMaxTextWidth(gBanner, gStyleMessageFont);
        DrawStringScaled(gBanner, (w - bw) / 2, h / 2 - 24, gStyleMessageFont);
    }
    if (gStatusCentre[0])
    {
        DrawStringScaled(gStatusCentre, (w - FrontendView::GetMaxTextWidth(gStatusCentre, gStyleTextFont)) / 2, h / 3, gStyleTextFont);
    }
    DebugDrawMarker(cam); // GTA2_NET_MARKER (dev/checks.cpp)
}
