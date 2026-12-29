// --loop-selftest: drives the loop UI through its real event handlers
// (synthesized wx mouse/key events on the lane, the waveform and the frame's
// char hook) and checks the resulting loop state. Owned by: loop piece.
#include "app/AppContext.h"
#include "app/Log.h"
#include "audio/PlaybackEngine.h"
#include "countin/CountIn.h"
#include "loop/LoopControls.h"
#include "loop/LoopLane.h"
#include "loop/LoopRange.h"
#include "loop/LoopSidePanel.h"
#include "loop/SongSections.h"
#include "loop/SectionNet.h"
#include "waveform/WaveformPanel.h"

#include <wx/event.h>
#include <wx/toplevel.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace rm {
namespace {

struct Tester {
    LoopControls& L;
    int fails = 0, passes = 0;

    void check(bool ok, const std::string& what, long long got = 0, long long want = 0)
    {
        if (ok) ++passes; else ++fails;
        Log("selftest %s: %s (got %lld, want %lld)", ok ? "PASS" : "FAIL", what.c_str(), got, want);
    }
    void mouse(wxWindow* w, wxEventType t, int x, int y)
    {
        wxMouseEvent e(t);
        e.m_x = x;
        e.m_y = y;
        e.SetEventObject(w);
        w->GetEventHandler()->ProcessEvent(e);
    }
    void mouse(wxWindow* w, wxEventType t, int x, int y, bool ctrl)
    {
        wxMouseEvent e(t);
        e.m_x = x;
        e.m_y = y;
        e.m_controlDown = ctrl;
        e.SetEventObject(w);
        w->GetEventHandler()->ProcessEvent(e);
    }
    void drag(wxWindow* w, int x0, int x1, int y, bool ctrl = false)
    {
        mouse(w, wxEVT_LEFT_DOWN, x0, y, ctrl);
        mouse(w, wxEVT_MOTION, (x0 + x1) / 2, y, ctrl);
        mouse(w, wxEVT_MOTION, x1, y, ctrl);
        mouse(w, wxEVT_LEFT_UP, x1, y, ctrl);
    }
    void key(int code, bool ctrl = false, bool shift = false)
    {
        wxWindow* top = wxGetTopLevelParent(&L);
        L.waveform()->SetFocus();
        wxKeyEvent e(wxEVT_CHAR_HOOK);
        e.m_keyCode = code;
        e.m_controlDown = ctrl;
        e.m_shiftDown = shift;
        e.SetEventObject(top);
        top->GetEventHandler()->ProcessEvent(e);
    }
    int x(int64_t f) const { return L.waveform()->frameToX(f); }
};

} // namespace

int RunLoopSelfTest(LoopControls& L)
{
    Tester T{L};
    auto& engine = AppContext::Get().engine();
    L.waitForAnalysis();
    const auto& bars = L.bars();
    const auto& beats = L.beats();
    if (bars.size() < 30) { Log("selftest FAIL: no bar grid"); return 1; }
    WaveformPanel* wave = L.waveform();
    wxWindow* lane = L.lane();
    wave->setView(bars[8], bars[24]);              // ~16 bars on screen
    L.clear();
    const double beat = L.beatFrames();
    const int ruleY = lane->GetClientSize().y - lane->FromDIP(8);
    const int chipY = lane->FromDIP(6);
    Log("selftest: lane %dx%d, %.1f px per beat", lane->GetClientSize().x, lane->GetClientSize().y, beat / L.framesPerPixel());

    // 0. section labels are unique (without case), even when names already end in a number
    {
        std::vector<Section> s;
        for (const char* n : {"B", "B", "B2", "Verse", "Verse", "Verse 2", "Chorus", "Riff 1", "Riff", "Riff", "A", "a", "", "",
                              "Solo 1", "Solo 1"})
            s.push_back({n, 0, 1});
        const auto lab = SectionLabels(s);
        std::string all;
        bool unique = true;
        for (size_t i = 0; i < lab.size(); ++i) {
            all += (i ? ", " : "") + lab[i];
            for (size_t j = 0; j < i; ++j)
                if (wxString::FromUTF8(lab[i]).IsSameAs(wxString::FromUTF8(lab[j]), false)) unique = false;
        }
        T.check(unique, "section labels are unique: " + all, unique, 1);
        T.check(lab[0] == "B1" && lab[1] == "B3" && lab[2] == "B2" && lab[5] == "Verse 2" && lab[6] == "Chorus" &&
                    lab[7] == "Riff 1" && lab[8] == "Riff 2" && lab[12] == "Section 1" && lab[15] == "Solo 1 (2)",
                "typed names kept, repeats numbered around them");
    }

    // 1. drag-select on the bar ruler, sloppy by a fraction of a beat: snaps to bars
    T.drag(lane, T.x(bars[12] + int64_t(beat * 0.2)), T.x(bars[14] - int64_t(beat * 0.15)), ruleY);
    T.check(L.loopA() == bars[12], "lane drag-select snaps A to bar 13", L.loopA(), bars[12]);
    T.check(L.loopB() == bars[14], "lane drag-select snaps B to bar 15", L.loopB(), bars[14]);
    T.check(L.enabled(), "new loop is enabled", L.enabled(), 1);

    // 2. drag the B handle to (almost) bar 17
    T.drag(lane, T.x(bars[14]), T.x(bars[16]) + 3, ruleY);
    T.check(L.loopB() == bars[16] && L.loopA() == bars[12], "drag B handle snaps to bar 17", L.loopB(), bars[16]);

    // 3. drag the A handle to near the 2nd beat of bar 13 -> beat snap
    auto bi = std::lower_bound(beats.begin(), beats.end(), bars[12]) - beats.begin();
    const int64_t beat2 = beats[size_t(bi + 1)];
    T.drag(lane, T.x(bars[12]), T.x(beat2) - 2, ruleY);
    T.check(L.loopA() == beat2, "drag A handle snaps to a beat", L.loopA(), beat2);

    // 4. move the whole loop by one bar (grab inside the bracket)
    L.setRegion(bars[12], bars[14], true);
    const int mid = (T.x(bars[12]) + T.x(bars[14])) / 2;
    T.drag(lane, mid, mid + (T.x(bars[13]) - T.x(bars[12])) + 2, ruleY);
    T.check(L.loopA() == bars[13] && L.loopB() - L.loopA() == bars[14] - bars[12], "drag inside bracket moves loop one bar",
            L.loopA(), bars[13]);

    // 5. waveform: grab the loop edge directly on the waveform
    L.setRegion(bars[12], bars[14], true);
    const int wy = wave->GetClientSize().y / 2;
    T.drag(wave, T.x(bars[14]), T.x(bars[15]) + 2, wy);
    T.check(L.loopB() == bars[15], "drag loop edge on the waveform (snapped)", L.loopB(), bars[15]);

    // 6. waveform drag-select callback (gesture owned by the waveform piece): the loop is exactly the drag
    wave->onRangeSelected(bars[18] + 300, bars[20] - 500);
    T.check(L.loopA() == bars[18] + 300 && L.loopB() == bars[20] - 500 && wave->selectionStart() == L.loopA() && wave->selectionEnd() == L.loopB(),
            "waveform drag-select loops exactly the dragged part (no snap; the highlight is the loop)", L.loopA(), bars[18] + 300);

    // 7. keyboard shortcuts
    L.setRegion(bars[12], bars[14], true);
    T.key(WXK_UP, true);
    T.check(L.loopB() == bars[16], "Ctrl+Up doubles the loop", L.loopB(), bars[16]);
    T.key(WXK_DOWN, true);
    T.check(L.loopB() == bars[14], "Ctrl+Down halves the loop", L.loopB(), bars[14]);
    T.key(WXK_PAGEDOWN);
    T.check(L.loopA() == bars[14] && L.loopB() == bars[16], "PgDn moves the loop forward by its length", L.loopA(), bars[14]);
    T.key(WXK_PAGEUP);
    T.check(L.loopA() == bars[12] && L.loopB() == bars[14], "PgUp moves it back", L.loopA(), bars[12]);
    T.key(WXK_RIGHT, true);
    T.check(L.loopA() == beats[size_t(bi + 1)], "Ctrl+Right nudges A one beat later", L.loopA(), beats[size_t(bi + 1)]);
    T.key(WXK_LEFT, true);
    T.check(L.loopA() == bars[12], "Ctrl+Left nudges A back", L.loopA(), bars[12]);
    auto be = std::lower_bound(beats.begin(), beats.end(), bars[14]) - beats.begin();
    T.key(WXK_LEFT, true, true);
    T.check(L.loopB() == beats[size_t(be - 1)], "Ctrl+Shift+Left nudges B one beat earlier", L.loopB(), beats[size_t(be - 1)]);
    engine.seek(bars[20] + int64_t(beat * 1.5));
    T.key('B');
    T.check(L.loopA() == bars[20] && L.loopB() == bars[21], "B loops the bar under the playhead", L.loopA(), bars[20]);
    T.key('L');
    T.check(!L.enabled(), "L turns the loop off", L.enabled(), 0);
    T.key('L');
    T.check(L.enabled(), "L turns it back on", L.enabled(), 1);

    // 7b. highlight part of the waveform, then turn the loop on: it loops exactly the highlight
    {
        const int64_t ha = bars[24] + int64_t(beat * 0.37), hb = bars[26] - int64_t(beat * 0.21);   // off the grid
        T.key('L');                                   // loop off (the B loop stays drawn)
        wave->setSelection(ha, hb);
        T.key('L');
        T.check(L.enabled() && L.loopA() == ha && L.loopB() == hb, "L after a highlight loops exactly the highlight",
                L.loopA(), ha);
        T.key('L');
        T.key('L');
        T.check(L.loopA() == ha && L.loopB() == hb, "L off / on again keeps that loop", L.loopA(), ha);
        engine.seek(bars[20] + int64_t(beat * 1.5));
        T.key('B');                                   // the loop changed after the highlight
        T.key('L');
        T.key('L');
        T.check(L.loopA() == bars[20] && L.loopB() == bars[21], "a highlight that was the loop follows it (B), so L off / on keeps the new loop", L.loopA(), bars[20]);
        // the edges of a loop that is on can be dragged on the ruler handles and from 6 px away
        const int ry = wave->rulerArea().y + wave->rulerArea().height / 2;
        T.drag(wave, T.x(bars[21]), T.x(bars[22]) + 2, ry);
        T.check(L.enabled() && L.loopB() == bars[22], "drag the end handle on the ruler", L.loopB(), bars[22]);
        T.drag(wave, T.x(bars[20]) + 6, T.x(bars[19]) + 2, wy);
        T.check(L.loopA() == bars[19], "grab the start edge 6 px off on the waveform", L.loopA(), bars[19]);
        // a loop that is off is not drawn, so its edge cannot be grabbed: a drag there highlights instead
        T.key('L');
        T.drag(wave, T.x(bars[22]), T.x(bars[23]) + 2, wy);
        T.check(!L.enabled() && L.loopA() == bars[19] && L.loopB() == bars[22] && wave->hasSelection(),
                "a loop that is off is left alone by a drag at its old edge", L.loopB(), bars[22]);
        T.key('L');
        wave->clearSelection();
        L.setRegion(bars[20], bars[21], true);
    }

    // 7c. round 9 loop-feel: the loop follows the highlight while it is on, Ctrl+drag highlights only,
    //     the "Loop this" chip, moving the whole loop on the time ruler, Esc, narrow-loop hit zones
    {
        L.setRegion(bars[12], bars[14], true);
        wave->clearSelection();
        const int x0 = T.x(bars[16]) + 5, x1 = T.x(bars[18]) - 7;
        T.drag(wave, x0, x1, wy);
        T.check(L.enabled() && wave->hasSelection() && L.loopA() == wave->selectionStart() && L.loopB() == wave->selectionEnd() &&
                    L.loopA() > bars[15] && L.loopB() < bars[18],
                "loop on: one drag moves the loop to exactly the dragged part", L.loopA(), wave->selectionStart());
        const int64_t la = L.loopA(), lb = L.loopB();
        T.drag(wave, T.x(bars[20]) + 4, T.x(bars[21]) - 4, wy, true);
        T.check(L.enabled() && L.loopA() == la && L.loopB() == lb && wave->hasSelection() && wave->selectionStart() > bars[20],
                "Ctrl+drag highlights without moving the loop", L.loopA(), la);
        // round 9 loop-feel i3: that highlight is an edit selection made while the loop was on, so L off / L on
        // brings the same loop back and keeps the highlight (it never replaces the loop)
        {
            const int64_t sa = wave->selectionStart(), sb = wave->selectionEnd();
            // round 9 loop-feel i4: every tip says what L does now; with the loop on it turns it off
            T.check(L.turnOnAction() == LoopControls::TurnOn::AlreadyOn && L.loopButtonTip().StartsWith("Click (or L): turn the loop") &&
                        L.chipTip().Contains("would turn the loop") && !L.chipTip().Contains("also loops it"),
                    "loop on + Ctrl+drag highlight: the Loop button's and Loop this tips say L turns the loop off", 0, 0);
            T.key('L');
            T.check(!L.enabled() && L.loopA() == la && wave->hasSelection() && wave->selectionStart() == sa && wave->selectionEnd() == sb,
                    "L off keeps a Ctrl+drag highlight", wave->selectionStart(), sa);
            {
                int64_t wa = -1, wb = -1;
                const auto act = L.turnOnAction(&wa, &wb);
                const wxString tip = L.loopButtonTip(), chipT = L.chipTip();
                T.check(act == LoopControls::TurnOn::RestoreKeepHighlight && wa == la && wb == lb &&
                            tip.Contains("bring back the loop") && !tip.Contains("loop exactly your highlight") &&
                            chipT.Contains("brings back the loop") && !chipT.Contains("also loops it") &&
                            wave->toastText().Contains("L brings back the loop"),
                        "loop off with that highlight: every tip and a note say L brings the loop back (not the highlight)", wa, la);
            }
            T.key('L');
            T.check(L.enabled() && L.loopA() == la && L.loopB() == lb && wave->hasSelection() && wave->selectionStart() == sa &&
                        wave->selectionEnd() == sb && L.lastOn() == LoopControls::LastOn::Restored && !wave->toastText().empty(),
                    "L on after a Ctrl+drag highlight brings the loop back (highlight kept, a note says so)", L.loopA(), la);
            // a highlight made while the loop is off is newer: L loops it
            T.key('L');
            T.drag(wave, T.x(bars[22]) + 4, T.x(bars[23]) - 4, wy);
            const int64_t na = wave->selectionStart(), nb = wave->selectionEnd();
            {
                int64_t wa = -1, wb = -1;
                const auto act = L.turnOnAction(&wa, &wb);
                T.check(act == LoopControls::TurnOn::Highlight && wa == na && wb == nb && L.loopButtonTip().Contains("loop exactly your highlight") &&
                            L.chipTip().Contains("also loops it"),
                        "a highlight made while the loop is off: the tips say L loops exactly it", wa, na);
            }
            T.key('L');
            T.check(L.enabled() && L.loopA() == na && L.loopB() == nb && L.lastOn() == LoopControls::LastOn::Highlight,
                    "a highlight made while the loop is off: L loops exactly it", L.loopA(), na);
            L.setRegion(la, lb, true);
            wave->setSelection(sa, sb);
        }
        const wxRect chip = wave->loopChipRect();
        T.check(!chip.IsEmpty(), "a highlight that is not the loop shows the Loop this chip", chip.width, 1);
        if (!chip.IsEmpty()) {
            const wxPoint c(chip.x + chip.width / 2, chip.y + chip.height / 2);
            T.mouse(wave, wxEVT_LEFT_DOWN, c.x, c.y);
            T.mouse(wave, wxEVT_LEFT_UP, c.x, c.y);
            engine.pause();
            T.check(L.enabled() && L.loopA() == wave->selectionStart() && L.loopB() == wave->selectionEnd() &&
                        wave->loopChipRect().IsEmpty(),
                    "a click on Loop this loops exactly the highlight (the chip goes)", L.loopA(), wave->selectionStart());
        }
        // move the whole loop by one bar on the time ruler (its length stays; the highlight that is the loop follows)
        L.setRegion(bars[12], bars[14], true);
        wave->setSelection(bars[12], bars[14]);
        const int ry = wave->rulerArea().y + wave->rulerArea().height / 2;
        const int mx = (T.x(bars[12]) + T.x(bars[14])) / 2;
        T.drag(wave, mx, mx + (T.x(bars[13]) - T.x(bars[12])) + 2, ry);
        T.check(L.loopA() == bars[13] && L.loopB() - L.loopA() == bars[14] - bars[12] && wave->selectionStart() == L.loopA() &&
                    wave->selectionEnd() == L.loopB(),
                "drag the loop on the time ruler moves it one bar (highlight follows)", L.loopA(), bars[13]);
        // an edge grabbed off its line keeps that offset (no jump to the pointer)
        const int64_t b0 = L.loopB();
        const bool snapWas = L.snapOn();
        L.setSnapOn(false);
        T.drag(wave, T.x(b0) + 5, T.x(b0) + 5 + 20, wy);
        const int64_t want = b0 + (wave->xToFrame(T.x(b0) + 25) - wave->xToFrame(T.x(b0) + 5));
        T.check(std::llabs(L.loopB() - want) <= int64_t(L.framesPerPixel()) + 1, "an edge drag keeps the grab offset (no jump)", L.loopB(), want);
        L.setSnapOn(snapWas);
        // narrow loops keep a middle to move them; edges are grabbed from 8 DIP outside
        const int t8 = wave->FromDIP(LoopControls::kEdgeTolDip);
        T.check(L.loopHitX(100 - t8, 100, 114, false) == WaveformPanel::LoopHitStart &&
                    L.loopHitX(114 + t8, 100, 114, false) == WaveformPanel::LoopHitEnd && L.loopHitX(114 + t8 + 1, 100, 114, false) == 0 &&
                    L.loopHitX(107, 100, 114, false) == 0,
                "hit zones on the lanes: edges from 8 DIP outside, a drag inside highlights", L.loopHitX(100 - t8, 100, 114, false), 1);
        // round 9 loop-feel i2: on the rulers a narrow loop has a move grip of kLoopMoveMinDip centered on it
        {
            const int gw = wave->FromDIP(WaveformPanel::kLoopMoveMinDip), n3 = wave->FromDIP(LoopControls::kEdgeNearDip);
            int g0 = 0, g1 = 0;
            wave->loopMoveGripX(100, 114, g0, g1);
            int moves = 0;
            for (int x = 40; x < 180; ++x) moves += L.loopHitX(x, 100, 114, true) == WaveformPanel::LoopHitMove;
            T.check(g1 - g0 == gw && L.loopHitX(107, 100, 114, true) == WaveformPanel::LoopHitMove &&
                        L.loopHitX(g0, 100, 114, true) == WaveformPanel::LoopHitMove && L.loopHitX(g1, 100, 114, true) == WaveformPanel::LoopHitMove &&
                        L.loopHitX(100 - n3, 100, 114, true) == WaveformPanel::LoopHitStart && L.loopHitX(114 + n3, 100, 114, true) == WaveformPanel::LoopHitEnd &&
                        moves >= gw - 2 * (2 * n3 + 2),
                    "ruler grip: a 14 px loop is moved by a 40 DIP grip, its edges near their lines", moves, gw);
            wave->loopMoveGripX(100, 300, g0, g1);
            T.check(g0 == 100 && g1 == 300 && L.loopHitX(200, 100, 300, true) == WaveformPanel::LoopHitMove,
                    "ruler grip: a wide loop is moved by its whole bar", g1 - g0, 200);
        }
        // round 9 loop-feel i2: stopped, Snap on, the playhead on the loop start (after L or Stop): a small drag of
        // the start edge moves it (it is not pulled back to the playhead or to where it was)
        {
            const bool snapWas2 = L.snapOn();
            L.setSnapOn(true);
            engine.pause();
            const int64_t a0 = bars[12] + int64_t(beat * 2.5), sb0 = bars[14] + int64_t(beat * 0.41);
            const int xa = T.x(a0);
            int unmoved = 0;
            for (int d : {3, 6, -3, -6}) {
                L.setRegion(a0, sb0, true);
                engine.seek(a0);
                T.drag(wave, xa - 3, xa - 3 + d, wy);
                if (L.loopA() == a0) ++unmoved;
                Log("selftest: start edge drag %+d px: %lld -> %lld", d, (long long)a0, (long long)L.loopA());
            }
            int64_t lastA = 0;
            {   // and with no grid in reach (beats / bars too close to snap to): exactly by the pointer
                const int64_t vs = wave->viewStart(), ve = wave->viewEnd();
                wave->setView(0, L.length());
                const int64_t a1 = bars[12] + int64_t(beat * 0.5), b1 = bars[20];
                L.setRegion(a1, b1, true);
                engine.seek(a1);
                const int gx1 = T.x(a1);
                T.drag(wave, gx1 - 3, gx1 + 3, wy);
                const int64_t want2 = a1 + (wave->xToFrame(gx1 + 3) - wave->xToFrame(gx1 - 3));
                lastA = L.loopA() - want2;
                if (std::llabs(lastA) > int64_t(L.framesPerPixel()) + 1) ++unmoved;
                wave->setView(vs, ve);
            }
            T.check(unmoved == 0, "stopped with the playhead on the start: small drags move the start edge (no snap back)", unmoved, 0);
            L.setSnapOn(snapWas2);
            L.setRegion(bars[12], bars[14], true);
            wave->setSelection(bars[12], bars[14]);
        }
        // Esc removes the loop and the highlight that was it
        T.key(WXK_ESCAPE);
        T.check(!L.hasRegion() && !wave->hasSelection(), "Esc removes the loop and its highlight", L.hasRegion(), 0);
        // turning the loop off and on keeps it, and a loop that is off is not drawn
        wave->setSelection(bars[12] + 1234, bars[14] - 777);
        T.key('L');
        const int64_t ka = L.loopA(), kb = L.loopB();
        T.key('L');
        T.check(!L.enabled() && L.hasRegion(), "L turns it off (the region is kept)", L.enabled(), 0);
        T.key('L');
        T.check(L.enabled() && L.loopA() == ka && L.loopB() == kb && ka == bars[12] + 1234, "L on again: the same loop, exact", L.loopA(), ka);
        wave->clearSelection();
        L.setRegion(bars[20], bars[21], true);
    }
    engine.seek(bars[20]);
    T.key(']');
    // ']' at the current A would make an empty loop: it must be refused
    T.check(L.loopB() == bars[21], "] refuses an empty loop", L.loopB(), bars[21]);
    engine.seek(bars[22]);
    T.key(']');
    T.check(L.loopB() == bars[22], "] sets B at the playhead", L.loopB(), bars[22]);

    // 8. sections: save, loop by digit, click a chip
    // (When the song's saved sections already hold this exact loop, M selects that section instead.)
    const size_t n0 = L.sections().size();
    const size_t want = n0 + (L.activeSection() >= 0 ? 0 : 1);
    T.key('M');
    T.check(L.sections().size() == want && L.activeSection() >= 0, "M saves the loop as a section", long(L.sections().size()), long(want));
    T.key('1');
    T.check(!L.sections().empty() && L.loopA() == L.sections()[0].a && L.loopB() == L.sections()[0].b, "1 loops section 1",
            L.loopA(), L.sections().empty() ? 0 : L.sections()[0].a);
    int target = -1;
    for (size_t i = 0; i < L.sections().size(); ++i)
        if (L.sections()[i].a > wave->viewStart() && L.sections()[i].b < wave->viewEnd()) { target = int(i); break; }
    if (target < 0) {
        L.addSection("Riff", bars[10], bars[12]);
        for (size_t i = 0; i < L.sections().size(); ++i) if (L.sections()[i].name == "Riff") target = int(i);
    }
    const auto sec = L.sections()[size_t(target)];
    T.drag(lane, (T.x(sec.a) + T.x(sec.b)) / 2, (T.x(sec.a) + T.x(sec.b)) / 2, chipY);   // a click
    T.check(L.loopA() == sec.a && L.loopB() == sec.b && L.activeSection() == target, "click a section chip loops it", L.loopA(), sec.a);
    L.renameSection(target, "Chorus riff");
    T.check(L.sections()[size_t(target)].name == "Chorus riff", "rename section", 1, 1);

    // 9. typed section edits never swallow neighbors; the strip shows exactly the list's boundaries
    {
        const std::vector<Section> saved = L.sections();
        const bool zc = L.zeroCross();
        L.setZeroCross(false);   // exact typed frames for the checks
        while (!L.sections().empty()) L.removeSection(0);
        const int64_t sr = kEngineSampleRate, minLen = sr / 20;
        L.addSection("Verse", 10 * sr, 20 * sr);
        L.addSection("Chorus", 20 * sr, 30 * sr);
        L.addSection("Solo", 30 * sr, 40 * sr);
        wave->setView(5 * sr, 45 * sr);
        auto* laneImpl = static_cast<LoopLane*>(lane);
        auto stripMatchesList = [&](const char* what) {
            const auto& s = L.sections();
            bool ok = true, ordered = true;
            for (size_t k = 0; k < s.size(); ++k)
                for (size_t m = k + 1; m < s.size(); ++m) {
                    const bool disjoint = s[k].b <= s[m].a || s[m].b <= s[k].a;
                    const bool nested = (s[k].a <= s[m].a && s[m].b <= s[k].b) || (s[m].a <= s[k].a && s[k].b <= s[m].b);
                    if (!disjoint && !nested) ordered = false;
                }
            long bad = 0;
            for (size_t k = 0; k < s.size(); ++k) {
                const int x0 = T.x(s[k].a), x1 = T.x(s[k].b);
                for (int px = x0 + 2; px < x1 - 2; ++px)
                    if (const int c = laneImpl->chipAtX(px); c != int(k) && !(c >= 0 && s[size_t(c)].a >= s[k].a && s[size_t(c)].b <= s[k].b && s[size_t(c)].b - s[size_t(c)].a < s[k].b - s[k].a)) { ++bad; ok = false; }
            }
            T.check(ordered, std::string(what) + ": sections are disjoint or nested, never cut across", ordered, 1);
            T.check(ok, std::string(what) + ": every listed section is drawn over its full typed range", bad, 0);
        };
        std::string err;
        // End typed far past the next section (into the one after): Chorus is trimmed, Solo untouched.
        bool ok = L.typeRange(0, RangeEdge::End, RangeUnit::Time, "0:35", &err);
        auto s = L.sections();
        T.check(ok && s.size() == 3, "section End past two neighbors keeps all 3 sections", long(s.size()), 3);
        T.check(s.size() == 3 && s[0].b == 30 * sr - minLen && s[1].a == s[0].b && s[1].b == 30 * sr,
                "Verse end clamped so Chorus keeps 50 ms, Chorus start follows", s.size() == 3 ? s[0].b : 0, 30 * sr - minLen);
        T.check(s.size() == 3 && s[2].a == 30 * sr && s[2].b == 40 * sr, "Solo untouched", s.size() == 3 ? s[2].a : 0, 30 * sr);
        T.check(!L.lastEditNote().empty(), "clamp/trim is reported to the user", long(L.lastEditNote().size()), 1);
        Log("selftest: note: %s", L.lastEditNote().c_str());
        stripMatchesList("after End edit");
        // End moved earlier on a shared boundary: the neighbor follows (no gap, no overlap).
        ok = L.typeRange(0, RangeEdge::End, RangeUnit::Time, "0:18", &err);
        s = L.sections();
        T.check(ok && s[0].b == 18 * sr && s[1].a == 18 * sr, "shared boundary moves both sections", s[1].a, 18 * sr);
        // Start typed back over the previous section: previous is trimmed, not hidden.
        ok = L.typeRange(2, RangeEdge::Start, RangeUnit::Time, "0:25", &err);
        s = L.sections();
        T.check(ok && s.size() == 3 && s[2].a == 25 * sr && s[1].b == 25 * sr && s[1].a == 18 * sr,
                "Solo start over Chorus trims Chorus end", s.size() == 3 ? s[1].b : 0, 25 * sr);
        stripMatchesList("after Start edit");
        // Start typed before the previous section's own start: clamped, nothing removed.
        ok = L.typeRange(2, RangeEdge::Start, RangeUnit::Time, "0:05", &err);
        s = L.sections();
        T.check(ok && s.size() == 3 && s[2].a == 18 * sr + minLen && s[1].b == s[2].a, "Start clamp keeps Chorus 50 ms",
                s.size() == 3 ? s[2].a : 0, 18 * sr + minLen);
        stripMatchesList("after clamped Start");
        // Nested riff: its End typed past its parent's end is held inside the parent.
        while (!L.sections().empty()) L.removeSection(0);
        L.addSection("Verse", 10 * sr, 20 * sr);
        L.addSection("Chorus", 20 * sr, 30 * sr);
        L.addSection("Solo", 30 * sr, 40 * sr);
        int riff = L.addSection("Riff", 22 * sr, 24 * sr);
        ok = L.typeRange(riff, RangeEdge::End, RangeUnit::Time, "0:33", &err);
        riff = L.lastEditedSection();
        s = L.sections();
        T.check(ok && s.size() == 4 && s[size_t(riff)].b == 30 * sr, "nested riff End held at its parent's end",
                s.size() == 4 ? s[size_t(riff)].b : 0, 30 * sr);
        stripMatchesList("after nested End");
        // Moving a riff (start typed past its end) so it would cover a whole section is refused, nothing changes.
        const auto before = L.sections();
        ok = L.typeRange(riff, RangeEdge::Start, RangeUnit::Time, "0:31", &err);   // -> 0:31..0:39 inside Solo: fine
        s = L.sections();
        T.check(ok && s.size() == 4, "riff moved inside another section", long(s.size()), 4);
        stripMatchesList("after move");
        L.addSection("Tag", 41 * sr, 42 * sr);
        const auto before2 = L.sections();
        riff = -1;
        for (size_t k = 0; k < L.sections().size(); ++k) if (L.sections()[k].name == "Riff") riff = int(k);
        ok = L.typeRange(riff, RangeEdge::Start, RangeUnit::Time, "0:40.5", &err);   // 8 s long: would cover Tag
        T.check(!ok && L.sections().size() == before2.size() && L.sections()[size_t(riff)].a == before2[size_t(riff)].a,
                "move that would cover a section is refused", ok, 0);
        Log("selftest: refused: %s", err.c_str());
        (void)before;
        L.setSections(saved);
        L.setZeroCross(zc);
    }

    // 9c. the eigen solver behind the section labels: A v = lambda v, ascending, orthonormal
    {
        const int n = 60;
        std::vector<double> a(size_t(n * n));
        uint32_t seed = 12345;
        auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return double(seed >> 8) / 16777216.0 - 0.5; };
        for (int i = 0; i < n; ++i)
            for (int j = i; j < n; ++j) a[size_t(i * n + j)] = a[size_t(j * n + i)] = rnd();
        std::vector<double> ev;
        std::vector<std::vector<double>> V;
        SymmetricEigen(a, n, ev, V);
        double worst = 0, orth = 0;
        bool sorted = true;
        for (int q = 0; q < n; ++q) {
            if (q && ev[size_t(q)] < ev[size_t(q - 1)]) sorted = false;
            for (int i = 0; i < n; ++i) {
                double r = -ev[size_t(q)] * V[size_t(q)][size_t(i)];
                for (int j = 0; j < n; ++j) r += a[size_t(i * n + j)] * V[size_t(q)][size_t(j)];
                worst = std::max(worst, std::abs(r));
            }
            for (int p = 0; p <= q; ++p) {
                double d = 0;
                for (int i = 0; i < n; ++i) d += V[size_t(p)][size_t(i)] * V[size_t(q)][size_t(i)];
                orth = std::max(orth, std::abs(d - (p == q ? 1.0 : 0.0)));
            }
        }
        T.check(sorted && worst < 1e-9 && orth < 1e-9, "symmetric eigen solver: residual and orthonormality below 1e-9",
                long(std::max(worst, orth) * 1e12), 1000);
    }
    {
        // The compiled section trees give the training script's probabilities on its reference rows.
        const double d = SectionTreesSelfCheck();
        T.check(d < 1e-9, "section trees: probabilities match the training script (sections_train.py) within 1e-9", long(d * 1e12), 1000);
    }
    {
        // The compiled section network gives the export script's outputs on its reference input.
        const double d = SectionNetSelfCheck();
        T.check(d >= 0 && d < 5e-3, "section network: outputs match the export script (sections_net_export.py) within 0.005", long(d * 1e6), 5000);
    }

    // 9b. re-detecting never replaces or cuts a section you saved, typed, renamed or resized
    {
        const std::vector<Section> saved = L.sections();
        L.setSections({});
        L.detectSections();
        const auto det = L.sections();
        bool allDetected = !det.empty();
        for (const auto& s : det) allDetected = allDetected && s.detected;
        T.check(allDetected && det.size() >= 3, "detect on an empty list: every section is marked detected", long(det.size()), 3);
        if (det.size() >= 3) {
            L.renameSection(0, "My intro");                                                  // renamed
            const int moved = L.setSectionRange(1, det[1].a + int64_t(beat), det[1].b);      // typed / resized
            const int64_t half = (det[2].a + det[2].b) / 2;
            L.addSection("Mine", half, std::min(L.length(), det[2].b + (det[2].b - det[2].a) / 2));   // saved, across a boundary
            std::vector<Section> mine;
            for (const auto& s : L.sections()) if (!s.detected) mine.push_back(s);
            T.check(mine.size() == 3, "renamed, resized and saved sections are yours", long(mine.size()), 3);
            (void)moved;
            L.detectSections();
            const auto after = L.sections();
            long kept = 0, overlaps = 0;
            for (const auto& m : mine)
                for (const auto& s : after)
                    if (!s.detected && s.name == m.name && s.a == m.a && s.b == m.b) { ++kept; break; }
            int64_t covered = 0;
            for (const auto& s : after) {
                if (!s.detected) continue;
                covered += s.b - s.a;
                for (const auto& m : mine) if (s.a < m.b && m.a < s.b) ++overlaps;
            }
            for (const auto& m : mine) covered += m.b - m.a;
            T.check(kept == 3, "re-detect keeps every section of yours exactly (name, start, end)", kept, 3);
            T.check(overlaps == 0, "detected sections only fill the time yours leave free", overlaps, 0);
            T.check(covered >= L.length() * 9 / 10, "detected sections fill the rest of the song", long(covered / kEngineSampleRate),
                    long(L.length() * 9 / 10 / kEngineSampleRate));
            L.detectSections();
            const auto again = L.sections();
            bool same = again.size() == after.size();
            for (size_t k = 0; same && k < again.size(); ++k)
                same = again[k].name == after[k].name && again[k].a == after[k].a && again[k].b == after[k].b && again[k].detected == after[k].detected;
            T.check(same, "re-detecting twice changes nothing", long(again.size()), long(after.size()));
            // Looping a detected section and saving the loop (M / "Save as section") makes that section yours.
            int pick = -1;
            for (size_t k = 0; k < again.size() && pick < 0; ++k) if (again[k].detected) pick = int(k);
            T.check(pick >= 0, "a detected section is left to loop", pick, 0);
            if (pick >= 0) {
                const Section before = again[size_t(pick)];
                L.loopSection(pick, false);
                const int got = L.addLoopAsSection();
                const auto now = L.sections();
                const bool mineNow = got == pick && got < int(now.size()) && !now[size_t(got)].detected &&
                                     now[size_t(got)].a == before.a && now[size_t(got)].b == before.b && now.size() == again.size();
                T.check(mineNow, "saving the loop of a detected section makes it yours (no copy, same range)", got, pick);
                L.detectSections();
                long keptSaved = 0;
                for (const auto& s : L.sections())
                    if (!s.detected && s.name == before.name && s.a == before.a && s.b == before.b) ++keptSaved;
                T.check(keptSaved == 1, "re-detect keeps the section saved from a detected loop", keptSaved, 1);
            }
        }
        L.setSections(saved);
    }

    // 10. Trainer count-in before every pass (one app-wide count-in setting, played by the engine):
    //     count-in, pass A..B, count-in, A again exactly one beat after the last click.
    {
        const CountInSettings savedCi = CountIn::Get().settings();
        const TrainerSettings savedT = L.trainer();
        const double savedSpeed = engine.speed();
        const bool wasOn = L.enabled();
        const int64_t a0 = L.loopA(), b0 = L.loopB();
        const int bpb = L.analysisReady() ? L.analysis().beatsPerBar : 4;
        TrainerSettings t = savedT;
        t.countInBeats = bpb;
        t.countInEveryPass = true;
        t.speedUp = false;
        L.setTrainer(t);
        T.check(CountIn::Get().settings().enabled && CountIn::Get().settings().bars == 1 && CountIn::Get().settings().everyPass,
                "trainer count-in writes the app-wide count-in (1 bar, every pass)", CountIn::Get().settings().bars, 1);
        CountInSettings two = CountIn::Get().settings();
        two.bars = 2;
        CountIn::Get().setSettings(two);
        T.check(L.trainer().countInBeats == 2 * bpb, "transport count-in length shows in the trainer", L.trainer().countInBeats, 2 * bpb);
        two.bars = 1;
        CountIn::Get().setSettings(two);

        // The trainer panel shows the exact count-in length and never rewrites it when another
        // trainer control is touched (3 beats chosen on the transport stays 3 beats).
        if (LoopSidePanel* side = L.sidePanelImpl()) {
            CountInSettings three = CountIn::Get().settings();
            three.bars = 0;
            three.beats = 3;
            three.everyPass = false;
            CountIn::Get().setSettings(three);
            T.check(side->countInLengthShown() == "3 beats", "trainer dropdown shows the transport's 3 beats",
                    long(side->countInLengthShown().length()), 7);
            side->clickTrainerSwitch(1);                                   // every pass on
            const CountInSettings& s1 = CountIn::Get().settings();
            T.check(s1.bars == 0 && s1.beats == 3 && s1.everyPass && s1.enabled, "every-pass switch keeps 3 beats", s1.bars * 100 + s1.beats, 3);
            side->clickTrainerSwitch(2);                                   // speed-up on, then off
            side->clickTrainerSwitch(2);
            const CountInSettings& s2 = CountIn::Get().settings();
            T.check(s2.bars == 0 && s2.beats == 3, "speed-up switch keeps 3 beats", s2.bars * 100 + s2.beats, 3);
            side->clickTrainerSwitch(0);                                   // count-in off, then on
            side->clickTrainerSwitch(0);
            const CountInSettings& s3 = CountIn::Get().settings();
            T.check(s3.enabled && s3.bars == 0 && s3.beats == 3, "count-in switch off/on keeps 3 beats", s3.bars * 100 + s3.beats, 3);
            side->chooseCountInLength(1);                                  // 2 bars
            T.check(CountIn::Get().settings().bars == 2 && side->countInLengthShown() == "2 bars", "trainer dropdown picks 2 bars",
                    CountIn::Get().settings().bars, 2);
            side->chooseCountInLength(2 + 4);                              // 5 beats
            T.check(CountIn::Get().settings().bars == 0 && CountIn::Get().settings().beats == 5, "trainer dropdown picks 5 beats",
                    CountIn::Get().settings().beats, 5);
            CountIn::Get().setSettings(two);
        }

        // Time signature: 3/4 makes 1 bar = 3 clicks (accent every 3) and 3-beat bars; back to detected.
        {
            const int det = L.analysis().detectedBeatsPerBar;
            const int other = det == 3 ? 4 : 3;
            L.setBeatsPerBar(other, false);
            const auto& g = L.bars();
            const double bfr = L.beatFrames();
            const double barBeats = g.size() > 30 ? double(g[30] - g[20]) / (10.0 * bfr) : 0.0;   // mean bar length in beats
            T.check(L.analysis().beatsPerBar == other && L.trainer().countInBeats == other && std::abs(barBeats - other) < 0.05,
                    "time signature change: 1-bar count-in and bar grid follow it (count, bar length x100 in beats)",
                    L.trainer().countInBeats * 1000 + std::lround(barBeats * 100), other * 1000 + other * 100);
            L.setBeatsPerBar(0, false);
            T.check(L.analysis().beatsPerBar == det && L.trainer().countInBeats == det, "back to the detected time signature",
                    L.analysis().beatsPerBar, det);
        }

        engine.setSpeed(1.0);
        L.setRegion(bars[12], bars[13], true);
        L.controller()->resetPasses();
        const int64_t a = L.loopA(), b = L.loopB();
        engine.timeStretch().prepare(engine.sampleRate(), kChannels, PlaybackEngine::kMaxBlock);
        engine.seek(a);
        const int64_t ci = engine.countInFramesForStart();
        const int64_t bf = CountIn::Get().generator()->beatFramesAt(1.0);
        const int64_t total = ci + (b - a) + engine.sampleRate() / 2 + ci + engine.sampleRate();
        std::vector<float> out = engine.renderOffline(total);
        out.resize(size_t(total) * kChannels, 0.0f);
        engine.seek(a);
        const auto clicks = FindCountInClicks(out, bf, float(CountIn::Get().settings().volume) / 100.0f);
        T.check(int(clicks.size()) == 2 * bpb, "count-in before pass 1 and before pass 2", long(clicks.size()), 2 * bpb);
        T.check(L.controller()->passes() == 1, "the count-in pass is counted once", L.controller()->passes(), 1);
        if (int(clicks.size()) == 2 * bpb) {
            const int64_t second = clicks[size_t(bpb)].frame;
            // (round 9) The clicks are the song's own beats before A, so they sit where the count-in's layout puts them.
            const CountInLayout lay = CountIn::Get().generator()->layoutFor(a, 1.0);
            bool spacing = lay.n == bpb;
            for (int k = 0; k < bpb && spacing; ++k)
                spacing = clicks[size_t(k)].frame == lay.at[k] && clicks[size_t(bpb + k)].frame == second + lay.at[k] &&
                          std::llabs(lay.at[k] - k * bf) < bf / 20 &&
                          clicks[size_t(k)].accent == (k == 0) && clicks[size_t(bpb + k)].accent == (k == 0);
            T.check(spacing, "both count-ins: one beat apart, beat 1 accented", second, ci + (b - a));
            T.check(second - ci == b - a, "pass 2 count-in starts right where the pass ends (B)",
                    second - ci, b - a);
            const int64_t m2 = second + ci;
            double d = 0;
            for (int64_t k = 0; k < engine.sampleRate() && m2 + k < total; ++k)
                for (int c = 0; c < kChannels; ++c)
                    d = std::max(d, double(std::abs(out[size_t(ci + k) * kChannels + c] - out[size_t(m2 + k) * kChannels + c])));
            T.check(d < 1e-6, "pass 2 starts on A one beat after its last click (same samples as pass 1)", long(d * 1e6), 0);
        }
        CountIn::Get().setSettings(savedCi);
        L.setTrainer(savedT);
        engine.setSpeed(savedSpeed);
        L.setRegion(a0, b0, wasOn);
    }

    Log("selftest: %d passed, %d failed", T.passes, T.fails);
    return T.fails;
}

} // namespace rm
