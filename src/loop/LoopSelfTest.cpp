// --loop-selftest: drives the loop UI through its real event handlers
// (synthesized wx mouse/key events on the lane, the waveform and the frame's
// char hook) and checks the resulting loop state. Owned by: loop piece.
#include "app/AppContext.h"
#include "app/Log.h"
#include "loop/LoopControls.h"
#include "waveform/WaveformPanel.h"

#include <wx/event.h>
#include <wx/toplevel.h>

#include <cmath>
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
    void drag(wxWindow* w, int x0, int x1, int y)
    {
        mouse(w, wxEVT_LEFT_DOWN, x0, y);
        mouse(w, wxEVT_MOTION, (x0 + x1) / 2, y);
        mouse(w, wxEVT_MOTION, x1, y);
        mouse(w, wxEVT_LEFT_UP, x1, y);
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

    // 6. waveform drag-select callback (gesture owned by the waveform piece)
    wave->onRangeSelected(bars[18] + 300, bars[20] - 500);
    T.check(L.loopA() == bars[18] && L.loopB() == bars[20], "waveform drag-select is snapped", L.loopA(), bars[18]);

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
    engine.seek(bars[20]);
    T.key(']');
    // ']' at the current A would make an empty loop: it must be refused
    T.check(L.loopB() == bars[21], "] refuses an empty loop", L.loopB(), bars[21]);
    engine.seek(bars[22]);
    T.key(']');
    T.check(L.loopB() == bars[22], "] sets B at the playhead", L.loopB(), bars[22]);

    // 8. sections: save, loop by digit, click a chip
    const size_t n0 = L.sections().size();
    T.key('M');
    T.check(L.sections().size() == n0 + 1 && L.activeSection() >= 0, "M saves the loop as a section", long(L.sections().size()), long(n0 + 1));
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

    Log("selftest: %d passed, %d failed", T.passes, T.fails);
    return T.fails;
}

} // namespace rm
