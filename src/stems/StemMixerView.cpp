#include "stems/StemMixerView.h"
#include "app/Log.h"
#include "ui/Icons.h"
#include "ui/Theme.h"

#include <wx/dcbuffer.h>
#include <wx/dcgraph.h>
#include <wx/graphics.h>
#include <wx/settings.h>

#include <algorithm>
#include <thread>
#include <chrono>
#include <cmath>

namespace rm {
namespace {

// Shared RiffMaster palette (ui/Theme.h).
const wxColour kBg = ui::C(ui::pal::bg0);
const wxColour kStrip = ui::C(ui::pal::bg1);
const wxColour kStripDim = ui::C(ui::pal::bg1);
const wxColour kLaneBg = ui::C(ui::pal::bg1);
const wxColour kText = ui::C(ui::pal::text);
const wxColour kDim = ui::C(ui::pal::text3);
const wxColour kFaint = ui::C(ui::pal::lineStrong);
const wxColour kCard = ui::C(ui::pal::bg1);
const wxColour kCardEdge = ui::C(ui::pal::line);
const wxColour kAccent = ui::C(ui::pal::accent);
const wxColour kPlayhead = ui::C(ui::pal::playhead);
const wxColour kMuteOn = ui::C(ui::pal::danger);
const wxColour kSoloOn = ui::C(ui::pal::solo);
const wxColour kInaudible(78, 83, 95);
const wxColour kControl = ui::C(ui::pal::bg3);
const wxColour kTrack = ui::C(ui::pal::bg4);
const wxColour kLoop = ui::C(ui::pal::loop);

ui::Icon StemIcon(const std::string& stem)
{
    if (stem == "vocals") return ui::Icon::Mic;
    if (stem == "drums") return ui::Icon::Drum;
    if (stem == "bass" || stem == "guitar") return ui::Icon::Guitar;
    if (stem == "piano") return ui::Icon::Piano;
    return ui::Icon::Sparkle;
}

wxGraphicsContext* GcOf(wxDC& dc)
{
    auto* g = dynamic_cast<wxGCDC*>(&dc);
    return g ? g->GetGraphicsContext() : nullptr;
}

// Stem tile: rounded square tinted with the stem color, icon on top.
void DrawStemTile(wxDC& dc, const wxRect& r, const std::string& stem, const wxColour& c, bool on)
{
    wxGraphicsContext* gc = GcOf(dc);
    if (!gc) return;
    ui::FillRoundRect(gc, r, r.height * 0.28, ui::Mix(ui::C(ui::pal::bg1), c, on ? 0.22 : 0.08));
    const double is = r.height * 0.58;
    ui::DrawIcon(gc, StemIcon(stem), r.x + (r.width - is) / 2, r.y + (r.height - is) / 2, is, on ? c : kDim);
}

wxColour Mix(const wxColour& a, const wxColour& b, double t)
{
    return wxColour(wxColour::ChannelType(a.Red() + (b.Red() - a.Red()) * t),
                    wxColour::ChannelType(a.Green() + (b.Green() - a.Green()) * t),
                    wxColour::ChannelType(a.Blue() + (b.Blue() - a.Blue()) * t));
}

wxString FineTime(double s)
{
    s = std::max(0.0, s);
    const int64_t cs = int64_t(std::llround(s * 100.0));
    return wxString::Format("%d:%02d.%02d", int(cs / 6000), int(cs / 100 % 60), int(cs % 100));
}

wxString TimeLabel(double s)
{
    const int t = int(s + 0.5);
    return wxString::Format("%d:%02d", t / 60, t % 60);
}

struct PresetState { std::vector<bool> mute, solo; std::vector<float> volume; };

bool PresetFor(const std::string& id, const StemMixer& m, PresetState& st)
{
    const int n = m.stemCount();
    st.mute.assign(size_t(n), false);
    st.solo.assign(size_t(n), false);
    st.volume.assign(size_t(n), 1.f);
    auto idx = [&](const char* name) {
        for (int i = 0; i < n; ++i) if (m.name(i) == name) return i;
        return -1;
    };
    if (id == "full") return true;
    if (id.rfind("no-", 0) == 0) {
        const int i = idx(id.substr(3).c_str());
        if (i < 0) return false;
        st.mute[size_t(i)] = true;
        return true;
    }
    if (id == "vocals-only" || id == "guitar-only") {
        const int i = idx(id == "vocals-only" ? "vocals" : "guitar");
        if (i < 0) return false;
        st.solo[size_t(i)] = true;
        return true;
    }
    if (id == "guitar-up") {   // the guitar clearly on top, the band quietly underneath to keep time with
        const int g = idx("guitar");
        if (g < 0) return false;
        for (int i = 0; i < n; ++i) if (i != g) st.volume[size_t(i)] = 0.25f;
        return true;
    }
    if (id == "rhythm") {
        const int d = idx("drums"), b = idx("bass");
        if (d < 0 || b < 0) return false;
        st.solo[size_t(d)] = st.solo[size_t(b)] = true;
        return true;
    }
    return false;
}

} // namespace

// ---------------------------------------------------------------------------

LanePeaks LanePeaks::Build(const AudioData& a, int bucket)
{
    LanePeaks p;
    p.bucket = bucket;
    const int64_t frames = a.frames();
    const size_t nb = size_t((frames + bucket - 1) / bucket);
    p.mn.assign(nb, 0.f);
    p.mx.assign(nb, 0.f);
    const float* s = a.samples.data();
    for (size_t b = 0; b < nb; ++b) {
        const int64_t f0 = int64_t(b) * bucket, f1 = std::min<int64_t>(frames, f0 + bucket);
        float mn = 0.f, mx = 0.f;
        for (int64_t f = f0; f < f1; ++f) {
            const float l = s[2 * f], r = s[2 * f + 1];
            const float v = std::fabs(l) > std::fabs(r) ? l : r;
            mn = std::min(mn, v);
            mx = std::max(mx, v);
        }
        p.mn[b] = mn;
        p.mx[b] = mx;
    }
    return p;
}

wxString StemMixerView::DisplayName(const std::string& stem, size_t stemCount)
{
    if (stem == "drums") return "Drums";
    if (stem == "bass") return "Bass";
    if (stem == "vocals") return "Vocals";
    if (stem == "guitar") return "Guitar";
    if (stem == "piano") return "Piano / keys";
    if (stem == "other") return stemCount <= 4 ? "Other (guitars, keys...)" : "Other";
    wxString s = wxString::FromUTF8(stem);
    if (!s.empty()) s[0] = wxToupper(s[0]);
    return s;
}

wxColour StemMixerView::StemColor(const std::string& stem)
{
    if (stem == "drums") return wxColour(255, 168, 64);
    if (stem == "bass") return wxColour(178, 120, 255);
    if (stem == "vocals") return wxColour(239, 108, 96);    // coral (was the guitar color until round 4)
    if (stem == "other") return wxColour(92, 214, 140);
    if (stem == "guitar") return wxColour(64, 200, 255);    // sky blue (swapped with vocals in round 4)
    if (stem == "piano") return wxColour(255, 213, 79);
    return wxColour(144, 164, 174);
}

bool StemMixerView::ApplyPreset(StemMixer& m, const std::string& id)
{
    PresetState st;
    if (!PresetFor(id, m, st)) return false;
    m.resetMix();
    for (int i = 0; i < m.stemCount(); ++i) {
        m.setMute(i, st.mute[size_t(i)]);
        m.setSolo(i, st.solo[size_t(i)]);
        m.setVolume(i, st.volume[size_t(i)]);
    }
    return true;
}

// ---------------------------------------------------------------------------

StemMixerView::StemMixerView(wxWindow* parent)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE | wxWANTS_CHARS)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(kBg);
    SetMinSize(FromDIP(wxSize(600, 260)));
    Bind(wxEVT_PAINT, &StemMixerView::onPaint, this);
    Bind(wxEVT_SIZE, &StemMixerView::onSize, this);
    for (auto ev : {wxEVT_LEFT_DOWN, wxEVT_LEFT_UP, wxEVT_LEFT_DCLICK, wxEVT_MOTION, wxEVT_MOUSEWHEEL})
        Bind(ev, &StemMixerView::onMouse, this);
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { m_drag = {}; });
}

void StemMixerView::showMessage(const wxString& title, const wxString& body,
                                const std::vector<std::string>& placeholderStems, bool error, const wxString& action)
{
    if (m_mode == Mode::Message && m_title == title && m_body == body && m_error == error && m_action == action &&
        m_placeholder == placeholderStems)
        return;
    m_mode = Mode::Message;
    m_action = action;
    m_actionRect = wxRect();
    m_title = title;
    m_body = body;
    m_error = error;
    m_placeholder = placeholderStems;
    // A song's stems are hundreds of MB: free them off the UI thread (an edit drops them).
    if (m_mixer || !m_peaks.empty()) std::thread([m = std::move(m_mixer), p = std::move(m_peaks)]() mutable { m.reset(); p.clear(); }).detach();
    m_mixer.reset();
    m_peaks.clear();
    m_cols.clear();
    Refresh(false);
}

void StemMixerView::showProgress(const std::vector<std::string>& stems, double progress, const wxString& stage,
                                 const wxString& detail)
{
    m_mode = Mode::Progress;
    m_placeholder = stems;
    m_progress = progress;
    m_stage = stage;
    m_detail = detail;
    m_mixer.reset();
    m_cols.clear();
    Refresh(false);
}

void StemMixerView::showMixer(std::shared_ptr<StemMixer> mixer, std::vector<LanePeaks> peaks)
{
    m_mode = Mode::Mixer;
    m_mixer = std::move(mixer);
    m_peaks = std::move(peaks);
    m_colsWidth = -1;
    updateView();
    layoutMixer();
    Refresh(false);
}

void StemMixerView::setPlayhead(int64_t frame)
{
    if (frame == m_playhead) return;
    m_playhead = frame;
    if (m_mode == Mode::Mixer) Refresh(false);
}

void StemMixerView::setLoop(int64_t a, int64_t b, bool on)
{
    if (b < a) std::swap(a, b);
    if (m_drag.what == Hit::Ruler || m_drag.what == Hit::LoopEdge) return;   // our own drag is the truth
    if (a == m_loopA && b == m_loopB && on == m_loopOn) return;
    m_loopA = a;
    m_loopB = b;
    m_loopOn = on;
    updateView();
    if (m_mode == Mode::Mixer) Refresh(false);
}

void StemMixerView::setZoomToLoop(bool on)
{
    m_zoomLoop = on;
    updateView();
    Refresh(false);
}

int64_t StemMixerView::viewStart() const { return m_v1 > m_v0 ? m_v0 : 0; }
int64_t StemMixerView::viewEnd() const
{
    return m_v1 > m_v0 ? m_v1 : (m_mixer ? std::max<int64_t>(1, m_mixer->length()) : 1);
}

void StemMixerView::updateView()
{
    const int64_t len = m_mixer ? m_mixer->length() : 0;
    if (!m_zoomLoop || m_loopB <= m_loopA || len <= 0) { m_v0 = m_v1 = 0; return; }
    const int64_t pad = std::max<int64_t>((m_loopB - m_loopA) / 8, 4410);   // context either side (>= 0.1 s)
    m_v0 = std::max<int64_t>(0, m_loopA - pad);
    m_v1 = std::min<int64_t>(len, m_loopB + pad);
    if (m_v1 - m_v0 < 22050) m_v1 = std::min<int64_t>(len, m_v0 + 22050);   // at least 0.5 s on screen
}

int StemMixerView::frameToX(int64_t f) const
{
    if (m_lanes.empty() || !m_mixer) return 0;
    const wxRect& l = m_lanes.front();
    const int64_t v0 = viewStart(), v1 = viewEnd();
    const double t = std::clamp(double(f - v0) / double(std::max<int64_t>(1, v1 - v0)), -0.01, 1.01);
    return l.x + int(std::floor(t * l.width));
}

int64_t StemMixerView::xToFrame(int x) const
{
    if (m_lanes.empty() || !m_mixer) return 0;
    const wxRect& l = m_lanes.front();
    const double t = std::clamp(double(x - l.x) / std::max(1, l.width), 0.0, 1.0);
    const int64_t v0 = viewStart(), v1 = viewEnd();
    return v0 + int64_t(t * double(v1 - v0));
}

int StemMixerView::loopEdgeAt(wxPoint p) const
{
    if (m_loopB <= m_loopA || m_lanes.empty()) return -1;
    if (p.y < m_ruler.y || p.y > m_lanes.back().GetBottom() || p.x < m_ruler.x - FromDIP(6) ||
        p.x > m_ruler.GetRight() + FromDIP(6))
        return -1;
    const int xa = frameToX(m_loopA), xb = frameToX(m_loopB), tol = FromDIP(6);
    const int da = std::abs(p.x - xa), db = std::abs(p.x - xb);
    if (da > tol && db > tol) return -1;
    return da < db ? 0 : 1;
}

void StemMixerView::onSize(wxSizeEvent& e)
{
    layoutMixer();
    Refresh(false);
    e.Skip();
}

// ---------------------------------------------------------------------------
// Layout

void StemMixerView::layoutMixer()
{
    const wxSize sz = GetClientSize();
    const int pad = FromDIP(12);
    const int n = m_mixer ? m_mixer->stemCount() : int(m_placeholder.size());
    m_header = wxRect(0, 0, sz.x, FromDIP(50));
    const int stripW = FromDIP(304);
    const int laneX = pad + stripW + FromDIP(8);
    const int laneW = std::max(FromDIP(40), sz.x - pad - laneX);
    m_ruler = wxRect(laneX, m_header.GetBottom() + 1, laneW, FromDIP(24));

    // Header controls (mixer mode only).
    wxClientDC dc(this);
    dc.SetFont(ui::Font(ui::Type::BodyStrong));
    const int bh = FromDIP(30);
    const int by = (m_header.height - bh) / 2;
    const int rw = dc.GetTextExtent("Reset").x + FromDIP(22);
    const int cw = dc.GetTextExtent("Compare original").x + FromDIP(22);
    m_reset = wxRect(sz.x - pad - rw, by, rw, bh);
    m_compare = wxRect(m_reset.x - FromDIP(8) - cw, by, cw, bh);
    m_chips.clear();
    dc.SetFont(ui::Font(ui::Type::Caption));
    const int quickW = dc.GetTextExtent("QUICK MIX").x + FromDIP(14);
    dc.SetFont(ui::Font(ui::Type::BodyStrong));
    if (m_mixer) {
        auto has = [&](const char* s) {
            for (int i = 0; i < n; ++i) if (m_mixer->name(i) == s) return true;
            return false;
        };
        // Full mix / Guitar only / Play along are the Stems tab's header toggle (G); the chips are the other
        // quick mixes, guitar first.
        std::vector<std::pair<std::string, wxString>> defs;
        if (!has("guitar")) defs.push_back({"full", "Full mix"});
        if (has("guitar")) defs.push_back({"guitar-up", "Guitar up, band quiet"});
        if (has("vocals")) defs.push_back({"no-vocals", "No vocals"});
        if (has("drums")) defs.push_back({"no-drums", "No drums"});
        if (has("bass")) defs.push_back({"no-bass", "No bass"});
        if (has("piano")) defs.push_back({"no-piano", "No keys"});
        if (!has("guitar") && has("other")) defs.push_back({"no-other", "No guitars/keys"});
        if (has("vocals")) defs.push_back({"vocals-only", "Vocals only"});
        if (has("drums") && has("bass")) defs.push_back({"rhythm", "Drums + bass"});
        int x = pad + stripW + FromDIP(8) + quickW;
        for (auto& [id, label] : defs) {
            const int w = dc.GetTextExtent(label).x + FromDIP(26);
            if (x + w > m_compare.x - FromDIP(12)) break;
            m_chips.push_back({id, label, wxRect(x, by, w, bh)});
            x += w + FromDIP(6);
        }
    }

    m_rows.clear(); m_lanes.clear(); m_mute.clear(); m_solo.clear(); m_vol.clear(); m_pan.clear(); m_compact.clear();
    if (n <= 0) return;
    const int top = m_ruler.GetBottom() + FromDIP(4);
    const int avail = std::max(FromDIP(40) * n, sz.y - top - pad);
    const int gap = FromDIP(6);
    // The guitar lane (the part being learned) gets ~1.7x the height of the others.
    auto isGuitar = [&](int i) {
        return m_mixer ? m_mixer->name(i) == "guitar" : (size_t(i) < m_placeholder.size() && m_placeholder[size_t(i)] == "guitar");
    };
    double weights = 0;
    for (int i = 0; i < n; ++i) weights += isGuitar(i) ? 1.7 : 1.0;
    const double unit = std::min(double(FromDIP(150)), double(avail) / weights);
    int y = top;
    for (int i = 0; i < n; ++i) {
        const int rowH = int(unit * (isGuitar(i) ? 1.7 : 1.0));
        const int h = rowH - gap;
        wxRect strip(pad, y, stripW, h);
        m_rows.push_back(strip);
        m_lanes.push_back(wxRect(laneX, y, laneW, h));
        const int bw = FromDIP(28), bhh = FromDIP(24);
        // Short rows (many stems in a small window): the same two lines, tightened -
        // [tile name ......... L -o- R] / [M][S] [volume ---- 100%]
        const bool compact = h < FromDIP(76);
        m_compact.push_back(compact);
        if (compact) {
            const int cb = FromDIP(20);
            const int cy = y + h - cb - FromDIP(4);
            wxRect mute(strip.x + FromDIP(12), cy, FromDIP(26), cb);
            wxRect solo(mute.GetRight() + FromDIP(5), cy, FromDIP(26), cb);
            m_mute.push_back(mute);
            m_solo.push_back(solo);
            const int vx = solo.GetRight() + FromDIP(14);
            m_vol.push_back(wxRect(vx, cy, strip.GetRight() - FromDIP(56) - vx, cb));
            const int pw = FromDIP(80);
            m_pan.push_back(wxRect(strip.GetRight() - FromDIP(14) - pw, y + FromDIP(6), pw, FromDIP(14)));
            y += rowH;
            continue;
        }
        const int by2 = y + h - bhh - std::min(FromDIP(10), h / 6);
        wxRect mute(strip.x + FromDIP(14), by2, bw, bhh);
        wxRect solo(mute.GetRight() + FromDIP(6), by2, bw, bhh);
        m_mute.push_back(mute);
        m_solo.push_back(solo);
        const int vx = solo.GetRight() + FromDIP(16);
        m_vol.push_back(wxRect(vx, by2, strip.GetRight() - FromDIP(58) - vx, bhh));
        const int pw = FromDIP(90);
        m_pan.push_back(wxRect(strip.GetRight() - FromDIP(14) - pw, y + std::min(FromDIP(14), h / 6), pw, FromDIP(18)));
        y += rowH;
    }
    m_colsWidth = -1;
}

void StemMixerView::buildColumns()
{
    if (!m_mixer || m_lanes.empty()) return;
    const int w = m_lanes[0].width;
    const int64_t v0 = viewStart(), v1 = viewEnd();
    if (w == m_colsWidth && m_cols.size() == m_peaks.size() && m_colsV0 == int(v0 / 64) && m_colsV1 == int(v1 / 64)) return;
    m_colsWidth = w;
    m_colsV0 = int(v0 / 64);
    m_colsV1 = int(v1 / 64);
    m_cols.assign(m_peaks.size(), {});
    const int64_t off = m_mixer->stemOffset();
    for (size_t i = 0; i < m_peaks.size(); ++i) {
        const LanePeaks& p = m_peaks[i];
        auto& cols = m_cols[i];
        cols.resize(size_t(std::max(0, w)));
        const int64_t nb = int64_t(p.mn.size());
        for (int x = 0; x < w; ++x) {
            const int64_t t0 = v0 + (v1 - v0) * x / w - off, t1 = v0 + (v1 - v0) * (x + 1) / w - off;
            int64_t b0 = std::clamp<int64_t>(t0 / p.bucket, 0, std::max<int64_t>(0, nb - 1));
            int64_t b1 = std::clamp<int64_t>((t1 + p.bucket - 1) / p.bucket, b0 + 1, nb);
            float mn = 0.f, mx = 0.f;
            for (int64_t b = b0; b < b1; ++b) { mn = std::min(mn, p.mn[size_t(b)]); mx = std::max(mx, p.mx[size_t(b)]); }
            cols[size_t(x)] = {mn, mx};
        }
    }
}

// ---------------------------------------------------------------------------
// Painting

void StemMixerView::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC pdc(this);
    wxGCDC dc(ui::CreateGc(pdc));
    dc.SetBackground(wxBrush(kBg));
    dc.Clear();
    dc.SetFont(ui::Font(ui::Type::Body));
    if (m_rows.size() != size_t(m_mixer ? m_mixer->stemCount() : int(m_placeholder.size()))) layoutMixer();

    const wxSize sz = GetClientSize();
    if (m_mode == Mode::Mixer && m_mixer) {
        buildColumns();
        drawHeader(dc);
        drawRuler(dc);
        for (int i = 0; i < m_mixer->stemCount(); ++i) drawRow(dc, i);
        drawLoop(dc);
        // playhead across all lanes
        if (!m_lanes.empty()) {
            const wxRect& l0 = m_lanes.front();
            const int x = frameToX(m_playhead);
            const bool visible = m_playhead >= viewStart() && m_playhead <= viewEnd();
            if (visible) {
            dc.SetPen(wxPen(kPlayhead, FromDIP(2)));
            dc.DrawLine(x, m_ruler.y, x, m_lanes.back().GetBottom());
            // time bubble on the ruler
            const double ps = FramesToSeconds(m_playhead, m_mixer->sampleRate());
            const wxString t = m_v1 > m_v0 ? FineTime(ps) : TimeLabel(ps);
            const wxSize te = dc.GetTextExtent(t);
            wxRect bub(x - te.x / 2 - FromDIP(5), m_ruler.y + 1, te.x + FromDIP(10), m_ruler.height - 2);
            bub.x = std::clamp(bub.x, m_ruler.x, m_ruler.GetRight() - bub.width);
            dc.SetBrush(wxBrush(kPlayhead));
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.DrawRoundedRectangle(bub, FromDIP(3));
            dc.SetTextForeground(*wxWHITE);
            dc.DrawText(t, bub.x + FromDIP(5), bub.y + (bub.height - te.y) / 2);
            }
            (void)l0;
        }
        return;
    }

    // Message / progress: placeholder lanes (if any) + a card on top.
    if (!m_placeholder.empty()) {
        drawRuler(dc);
        drawLanes(dc, m_placeholder, true);
        // dim the lanes under the card
        dc.SetBrush(wxBrush(wxColour(kBg.Red(), kBg.Green(), kBg.Blue(), m_mode == Mode::Progress ? 110 : 150)));
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.DrawRectangle(0, m_header.GetBottom(), sz.x, sz.y);
    }
    drawCard(dc, wxRect(0, 0, sz.x, sz.y));
}

void StemMixerView::drawHeader(wxDC& dc)
{
    const int pad = FromDIP(12);
    const bool orig = m_mixer->playingOriginal();
    const wxString state = m_mixer->compareOriginal() ? "Original (A/B compare)"
                           : orig                     ? "Original mix (all stems flat)"
                                                      : "Your stem mix";
    dc.SetFont(ui::Font(ui::Type::Caption));
    dc.SetTextForeground(kDim);
    dc.DrawText("NOW PLAYING", pad + FromDIP(2), FromDIP(7));
    dc.SetFont(ui::Font(ui::Type::BodyStrong));
    dc.SetTextForeground(orig ? kText : kAccent);
    dc.DrawText(state, pad + FromDIP(2), FromDIP(24));

    const std::string active = activePreset();
    wxGraphicsContext* gc = GcOf(dc);
    auto pill = [&](const wxRect& r, const wxString& label, bool on, const wxColour& onColor) {
        if (gc) ui::FillRoundRect(gc, r, r.height / 2.0, on ? onColor : ui::C(ui::pal::bg2), on ? wxNullColour : kFaint);
        dc.SetFont(ui::Font(ui::Type::BodyStrong));
        dc.SetTextForeground(on ? ui::C(ui::pal::onAccent) : kText);
        const wxSize te = dc.GetTextExtent(label);
        dc.DrawText(label, r.x + (r.width - te.x) / 2, r.y + (r.height - te.y) / 2);
    };
    if (!m_chips.empty()) {
        dc.SetFont(ui::Font(ui::Type::Caption));
        dc.SetTextForeground(kDim);
        const wxString q = "QUICK MIX";
        const wxSize qe = dc.GetTextExtent(q);
        dc.DrawText(q, m_chips.front().rect.x - qe.x - FromDIP(12), m_chips.front().rect.y + (m_chips.front().rect.height - qe.y) / 2);
    }
    for (const auto& c : m_chips) pill(c.rect, c.label, c.id == active && !m_mixer->compareOriginal(), kAccent);
    pill(m_compare, "Compare original", m_mixer->compareOriginal(), kSoloOn);
    pill(m_reset, "Reset", false, kAccent);
}

void StemMixerView::drawRuler(wxDC& dc)
{
    const wxRect& r = m_ruler;
    const int sr = m_mixer ? m_mixer->sampleRate() : 44100;
    const double s0 = m_mixer ? FramesToSeconds(viewStart(), sr) : 0.0;
    const double secs = m_mixer ? FramesToSeconds(viewEnd() - viewStart(), sr) : 0.0;
    if (secs <= 0 || r.width <= 0) return;
    static const double steps[] = {0.1, 0.25, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300};
    double step = steps[11];
    for (double s : steps) if (r.width * s / secs >= FromDIP(56)) { step = s; break; }
    dc.SetFont(ui::Font(ui::Type::Small));
    dc.SetTextForeground(kDim);
    dc.SetPen(wxPen(kFaint));
    const wxRect rangeRect = m_mode == Mode::Mixer ? rangeLabelRect() : wxRect();
    for (double t = std::ceil(s0 / step - 1e-9) * step; t <= s0 + secs; t += step) {
        const int x = r.x + int((t - s0) / secs * r.width);
        dc.DrawLine(x, r.GetBottom() - FromDIP(5), x, r.GetBottom() + 1);
        const wxString lab = step < 1 ? FineTime(t) : TimeLabel(t);
        const int lw = dc.GetTextExtent(lab).x;
        if (x + lw + FromDIP(4) >= r.GetRight()) continue;
        if (!rangeRect.IsEmpty() && x + lw + FromDIP(8) > rangeRect.x - FromDIP(6) && x < rangeRect.GetRight() + FromDIP(8)) continue;
        if (m_mode == Mode::Mixer && m_mixer && m_loopB > m_loopA) {
            // the A / B grab tabs (14 DIP wide, right of A and left of B) would cut the label off
            const int xa = frameToX(m_loopA), xb = std::max(frameToX(m_loopB), xa + 1), tw = FromDIP(14);
            const int l0 = x + FromDIP(1), l1 = x + FromDIP(5) + lw;
            if ((l1 > xa - FromDIP(2) && l0 < xa + tw + FromDIP(2)) || (l1 > xb - tw - FromDIP(2) && l0 < xb + FromDIP(2))) continue;
        }
        if (m_mode == Mode::Mixer && m_mixer && m_playhead >= viewStart() && m_playhead <= viewEnd()) {
            const int px = frameToX(m_playhead);   // the playhead's own time bubble covers this span
            if (x + lw + FromDIP(4) > px - FromDIP(34) && x < px + FromDIP(34)) continue;
        }
        dc.DrawText(lab, x + FromDIP(3), r.y + FromDIP(3));
    }
    if (m_v1 > m_v0) {   // zoomed: say so at the left end of the ruler
        dc.SetTextForeground(kLoop);
        const wxString z = "ZOOMED TO LOOP";
        dc.SetFont(ui::Font(ui::Type::Caption));
        dc.DrawText(z, r.x - dc.GetTextExtent(z).x - FromDIP(10), r.y + FromDIP(5));
    }
}

void StemMixerView::drawLoop(wxDC& dc)
{
    if (m_loopB <= m_loopA || m_lanes.empty() || !m_mixer) return;
    const int xa = frameToX(m_loopA), xb = std::max(frameToX(m_loopB), frameToX(m_loopA) + 1);
    const int top = m_ruler.y, bottom = m_lanes.back().GetBottom();
    // band over every lane: the loop is the same phrase in every stem
    dc.SetPen(*wxTRANSPARENT_PEN);
    // (lighter when zoomed to the loop - then the band is most of the view - and over silent lanes, so a
    // soloed guitar stays the one bright thing on screen)
    const int alpha = (m_loopOn ? 34 : 14) / (m_v1 > m_v0 ? 2 : 1);
    dc.SetBrush(wxBrush(ui::C(ui::pal::loop, alpha)));
    dc.DrawRectangle(xa, top, xb - xa, m_ruler.height);
    for (size_t i = 0; i < m_lanes.size(); ++i) {
        const wxRect& l = m_lanes[i];
        const bool audible = m_mixer->audible(int(i));
        dc.SetBrush(wxBrush(ui::C(ui::pal::loop, audible ? alpha : alpha / 3)));
        const int y0 = i == 0 ? m_ruler.GetBottom() + 1 : m_lanes[i - 1].GetBottom() + 1;
        dc.DrawRectangle(xa, y0, xb - xa, l.GetBottom() - y0 + 1);
    }
    // edges, full height
    dc.SetPen(wxPen(ui::C(ui::pal::loop, m_loopOn ? 235 : 120), FromDIP(2)));
    dc.DrawLine(xa, top, xa, bottom);
    dc.DrawLine(xb, top, xb, bottom);
    // ruler: solid amber bar between the edges with the exact range, A / B grab tabs at the ends
    const int rh = m_ruler.height;
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(ui::C(ui::pal::loop, m_loopOn ? 255 : 110)));
    dc.DrawRectangle(xa, m_ruler.y + rh - FromDIP(5), xb - xa, FromDIP(5));
    dc.SetFont(ui::Font(ui::Type::Caption));
    const int tw = FromDIP(14), th = rh - FromDIP(6);
    auto tab = [&](int x, const wxString& t, bool left) {
        wxRect r(left ? x : x - tw, m_ruler.y + FromDIP(1), tw, th);
        dc.SetBrush(wxBrush(ui::C(ui::pal::loop, m_loopOn ? 255 : 130)));
        dc.DrawRoundedRectangle(r, FromDIP(3));
        dc.SetTextForeground(ui::C(ui::pal::onAccent));
        const wxSize te = dc.GetTextExtent(t);
        dc.DrawText(t, r.x + (r.width - te.x) / 2, r.y + (r.height - te.y) / 2);
    };
    tab(xa, "A", true);
    tab(xb, "B", false);
    wxString label;
    const wxRect lr = rangeLabelRect(&label);
    if (lr.IsEmpty()) return;
    dc.SetFont(ui::Font(ui::Type::Small));
    const wxSize le = dc.GetTextExtent(label);
    const int lx = lr.x;
    const wxRect bg(lr.x - FromDIP(4), m_ruler.y + FromDIP(1), lr.width + FromDIP(8), th);
    dc.SetBrush(wxBrush(kBg));
    dc.DrawRoundedRectangle(bg, FromDIP(3));
    dc.SetTextForeground(m_loopOn ? kLoop : kDim);
    dc.DrawText(label, lx, bg.y + (bg.height - le.y) / 2);
}

// Where the exact loop range ("0:58.250 - 1:04.125 (5.875 s)") goes on the ruler: inside the band after the A tab,
// clear of the playhead's time bubble; outside the band when it does not fit. The ruler's own time labels skip
// this rect, so nothing is drawn half-hidden under it.
wxRect StemMixerView::rangeLabelRect(wxString* text) const
{
    if (m_loopB <= m_loopA || m_lanes.empty() || !m_mixer) return {};
    const int xa = frameToX(m_loopA), xb = std::max(frameToX(m_loopB), frameToX(m_loopA) + 1);
    const int tw = FromDIP(14);
    const double sa = FramesToSeconds(m_loopA, m_mixer->sampleRate()), sb = FramesToSeconds(m_loopB, m_mixer->sampleRate());
    auto exact = [](double s) {
        const int64_t ms = int64_t(std::llround(std::max(0.0, s) * 1000.0));
        return wxString::Format("%d:%02d.%03d", int(ms / 60000), int(ms / 1000 % 60), int(ms % 1000));
    };
    const wxString label = exact(sa) + wxString::FromUTF8(" \xE2\x80\x93 ") + exact(sb) + wxString::Format("  (%.3f s)", sb - sa);
    const wxSize le = ui::TextExtent(ui::Font(ui::Type::Small), label);
    int lx = xa + tw + FromDIP(6);
    if (m_playhead >= viewStart() && m_playhead <= viewEnd()) {                 // keep clear of the playhead bubble
        const int px = frameToX(m_playhead), half = FromDIP(34);
        if (lx < px + half && lx + le.x > px - half) lx = px + half + FromDIP(6);
    }
    if (lx + le.x > xb - tw - FromDIP(6)) lx = xb + FromDIP(6);                 // narrow loop: label outside, right
    if (lx + le.x > m_ruler.GetRight()) lx = xa - tw - FromDIP(6) - le.x;      // ...or left
    if (text) *text = label;
    return wxRect(lx, m_ruler.y, le.x, m_ruler.height);
}

void StemMixerView::drawPlaceholderLane(wxDC& dc, const wxRect& r, const wxColour& c)
{
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(kLaneBg));
    dc.DrawRoundedRectangle(r, FromDIP(8));
    // a soft "sketch" of a waveform so the lanes read as audio tracks-to-be: one filled outline
    // (a single draw call; ~470 separate lines per lane took ~0.4 s per repaint on a CPU saturated by
    // the separation, which starved the event loop)
    const int mid = r.y + r.height / 2;
    std::vector<wxPoint> pts;
    pts.reserve(size_t(r.width) + 4);
    auto env = [&](int x) {
        const double v = 0.18 + 0.12 * std::sin(x * 0.021) * std::sin(x * 0.0037 + 1.3) + 0.06 * std::sin(x * 0.31);
        return int(v * r.height) / 2;
    };
    for (int x = r.x + 2; x < r.GetRight() - 1; x += 3) pts.emplace_back(x, mid - env(x));
    for (int x = ((r.GetRight() - 2 - (r.x + 2)) / 3) * 3 + r.x + 2; x >= r.x + 2; x -= 3) pts.emplace_back(x, mid + env(x));
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(Mix(kLaneBg, c, 0.16)));
    if (pts.size() >= 3) dc.DrawPolygon(int(pts.size()), pts.data());
}

void StemMixerView::drawLanes(wxDC& dc, const std::vector<std::string>& names, bool placeholder)
{
    for (size_t i = 0; i < names.size() && i < m_rows.size(); ++i) {
        const wxColour c = StemColor(names[i]);
        const wxRect& s = m_rows[i];
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(kStripDim));
        dc.DrawRoundedRectangle(s, FromDIP(10));
        const int tile = FromDIP(30);
        DrawStemTile(dc, wxRect(s.x + FromDIP(12), s.y + FromDIP(10), tile, tile), names[i], c, true);
        dc.SetFont(ui::Font(ui::Type::BodyStrong));
        dc.SetTextForeground(kText);
        const int th = dc.GetTextExtent("Ag").y;
        dc.DrawText(DisplayName(names[i], names.size()), s.x + FromDIP(12) + tile + FromDIP(10), s.y + FromDIP(10) + (tile - th) / 2);
        if (placeholder) drawPlaceholderLane(dc, m_lanes[i], c);
    }
}

void StemMixerView::drawRow(wxDC& dc, int i)
{
    const size_t si = size_t(i);
    const std::string& name = m_mixer->name(i);
    const bool audible = m_mixer->audible(i);
    const bool stemsLive = !m_mixer->compareOriginal();
    const wxColour base = StemColor(name);
    const wxColour c = audible ? base : kInaudible;
    const wxRect& s = m_rows[si];

    // strip
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(audible ? kStrip : ui::Mix(kStrip, kBg, 0.5)));
    dc.DrawRoundedRectangle(s, FromDIP(10));
    const bool compact = si < m_compact.size() && m_compact[si];
    const int tile = compact ? FromDIP(20) : FromDIP(30);
    const int ty0 = compact ? s.y + FromDIP(4) : s.y + std::min(FromDIP(10), s.height / 8);
    DrawStemTile(dc, wxRect(s.x + FromDIP(12), ty0, tile, tile), name, base, audible);
    dc.SetFont(ui::Font(ui::Type::BodyStrong));
    dc.SetTextForeground(audible ? kText : kDim);
    const int nameH = dc.GetTextExtent("Ag").y;
    const int nameX = s.x + FromDIP(12) + tile + FromDIP(compact ? 8 : 10);
    const int nameMax = m_pan[si].x - FromDIP(22) - nameX;
    wxString shown = DisplayName(name, size_t(m_mixer->stemCount()));
    if (dc.GetTextExtent(shown).x > nameMax) {
        const wxString ell = wxString::FromUTF8("\xE2\x80\xA6");
        while (shown.length() > 1 && dc.GetTextExtent(shown + ell).x > nameMax) shown.RemoveLast();
        shown = shown.Trim() + ell;
    }
    dc.DrawText(shown, nameX, ty0 + (tile - nameH) / 2);

    // M / S
    auto button = [&](const wxRect& r, const wxString& label, bool on, const wxColour& onColor) {
        dc.SetBrush(wxBrush(on ? onColor : kControl));
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.DrawRoundedRectangle(r, FromDIP(6));
        dc.SetFont(ui::Font(ui::Type::BodyStrong));
        dc.SetTextForeground(on ? ui::C(ui::pal::bg0) : kText);
        const wxSize te = dc.GetTextExtent(label);
        dc.DrawText(label, r.x + (r.width - te.x) / 2, r.y + (r.height - te.y) / 2);
    };
    button(m_mute[si], "M", m_mixer->mute(i), kMuteOn);
    button(m_solo[si], "S", m_mixer->solo(i), kSoloOn);

    // volume fader
    const wxRect& v = m_vol[si];
    const int ty = v.y + v.height / 2;
    const float vol = m_mixer->volume(i);
    const int kx = v.x + int(vol / StemMixer::kMaxVolume * v.width);
    const int unityX = v.x + int(1.f / StemMixer::kMaxVolume * v.width);
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(kTrack));
    dc.DrawRoundedRectangle(wxRect(v.x, ty - FromDIP(2), v.width, FromDIP(4)), FromDIP(2));
    dc.SetBrush(wxBrush(c));
    dc.DrawRoundedRectangle(wxRect(v.x, ty - FromDIP(2), std::max(0, kx - v.x), FromDIP(4)), FromDIP(2));
    dc.SetPen(wxPen(kDim));
    dc.DrawLine(unityX, ty - FromDIP(6), unityX, ty - FromDIP(3));
    dc.DrawLine(unityX, ty + FromDIP(3), unityX, ty + FromDIP(6));
    dc.SetBrush(wxBrush(audible ? kText : kDim));
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.DrawCircle(kx, ty, FromDIP(7));
    dc.SetFont(ui::Font(ui::Type::Body));
    dc.SetTextForeground(audible ? kText : kDim);
    const wxString pct = wxString::Format("%d%%", int(std::lround(vol * 100)));
    dc.DrawText(pct, v.GetRight() + FromDIP(10), ty - dc.GetTextExtent(pct).y / 2);

    // pan
    const wxRect& p = m_pan[si];
    const float pan = m_mixer->pan(i);
    const int py = p.y + p.height / 2;
    const int cx = p.x + p.width / 2;
    const int px = cx + int(pan * (p.width / 2));
    dc.SetFont(ui::Font(ui::Type::Caption));
    dc.SetTextForeground(kDim);
    // L / R at the ends (Moises-style); the exact value shows while off-center.
    const wxSize lte = dc.GetTextExtent("L");
    dc.SetTextForeground(pan < -0.005f ? kText : kDim);
    dc.DrawText("L", p.x - FromDIP(8) - lte.x, py - lte.y / 2);
    dc.SetTextForeground(pan > 0.005f ? kText : kDim);
    dc.DrawText("R", p.GetRight() + FromDIP(6), py - lte.y / 2);
    if (std::fabs(pan) >= 0.005f) {
        const wxString pl = wxString::Format("%s%d", pan < 0 ? "L" : "R", int(std::lround(std::fabs(pan) * 100)));
        const wxSize pte = dc.GetTextExtent(pl);
        dc.SetTextForeground(kDim);
        dc.DrawText(pl, p.x + (p.width - pte.x) / 2, py + FromDIP(7));
    }
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(kTrack));
    dc.DrawRoundedRectangle(wxRect(p.x, py - FromDIP(2), p.width, FromDIP(4)), FromDIP(2));
    dc.SetBrush(wxBrush(c));
    const int a = std::min(cx, px), b = std::max(cx, px);
    dc.DrawRectangle(wxRect(a, py - FromDIP(2), std::max(1, b - a), FromDIP(4)));
    dc.SetPen(wxPen(kDim));
    dc.DrawLine(cx, py - FromDIP(6), cx, py + FromDIP(6));
    dc.SetBrush(wxBrush(audible ? kText : kDim));
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.DrawCircle(px, py, FromDIP(5));

    // lane
    const wxRect& l = m_lanes[si];
    const wxColour laneBg = audible ? ui::Mix(kLaneBg, base, 0.12) : kLaneBg;
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(laneBg));
    dc.DrawRoundedRectangle(l, FromDIP(8));
    const int mid = l.y + l.height / 2;
    dc.SetPen(wxPen(ui::Mix(laneBg, base, audible ? 0.3 : 0.1)));
    dc.DrawLine(l.x, mid, l.GetRight(), mid);
    if (si < m_cols.size()) {
        const auto& cols = m_cols[si];
        // Normalize each lane to its stem's peak so quiet stems stay readable; the fader scales it.
        float peak = 0.05f;
        for (const auto& cp : cols) peak = std::max({peak, -cp.first, cp.second});
        const double amp = (l.height / 2.0 - 3) / peak * (stemsLive ? std::min(1.f, vol) * 0.85 + 0.15 : 1.0);
        const wxColour wc = audible ? c : Mix(kLaneBg, kInaudible, 0.8);
        // One filled min/max outline per lane (a single draw call instead of one line per pixel column:
        // repaints stay cheap at the 30 Hz playhead rate, also while another song is being separated).
        std::vector<wxPoint> pts;
        pts.reserve(cols.size() * 2 + 2);
        for (size_t x = 0; x < cols.size(); ++x)
            pts.emplace_back(l.x + int(x), std::max(l.y + 1, mid - int(cols[x].second * amp)));
        for (size_t x = cols.size(); x-- > 0;)
            pts.emplace_back(l.x + int(x), std::min(l.GetBottom() - 1, std::max(mid - int(cols[x].second * amp) + 1,
                                                                             mid - int(cols[x].first * amp) + 1)));
        dc.SetPen(wxPen(wc));
        dc.SetBrush(wxBrush(wc));
        if (pts.size() >= 3) dc.DrawPolygon(int(pts.size()), pts.data());
    }
    if (!audible) {
        dc.SetFont(ui::Font(ui::Type::Caption));
        dc.SetTextForeground(kDim);
        wxString why = "MUTED";
        if (!m_mixer->mute(i)) {
            wxString soloed;
            for (int k = 0; k < m_mixer->stemCount(); ++k)
                if (m_mixer->solo(k)) soloed += (soloed.empty() ? "" : " + ") + DisplayName(m_mixer->name(k), size_t(m_mixer->stemCount())).Upper();
            why = "SILENT" + wxString::FromUTF8("  \xC2\xB7  ") + soloed + " SOLOED";
        }
        const wxSize we = dc.GetTextExtent(why);
        wxRect tag(l.x + FromDIP(8), l.y + FromDIP(6), we.x + FromDIP(12), we.y + FromDIP(4));
        // Never under a loop edge (the amber lines are drawn over the lanes): first place that is clear of
        // both edges, from the lane's left end, just right of A, just right of B.
        if (m_loopB > m_loopA) {
            const int xa = frameToX(m_loopA), xb = std::max(frameToX(m_loopB), xa + 1), m = FromDIP(6);
            auto clear = [&](int x) {
                const int x1 = x + tag.width;
                return x1 <= l.GetRight() - FromDIP(4) && !(x1 > xa - m && x < xa + m) && !(x1 > xb - m && x < xb + m);
            };
            for (int x : {tag.x, xa + FromDIP(10), xb + FromDIP(10)})
                if (x >= tag.x && clear(x)) { tag.x = x; break; }
        }
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(ui::C(ui::pal::bg0, 200)));
        dc.DrawRoundedRectangle(tag, FromDIP(4));
        dc.DrawText(why, tag.x + FromDIP(6), tag.y + FromDIP(2));
    }
}

std::vector<wxString> StemMixerView::wrap(wxDC& dc, const wxString& text, int width) const
{
    std::vector<wxString> lines;
    for (const wxString& para : wxSplit(text, '\n')) {
        wxString line;
        for (const wxString& word : wxSplit(para, ' ')) {
            const wxString trial = line.empty() ? word : line + " " + word;
            if (dc.GetTextExtent(trial).x > width && !line.empty()) { lines.push_back(line); line = word; }
            else line = trial;
        }
        lines.push_back(line);
    }
    return lines;
}

void StemMixerView::drawCard(wxDC& dc, const wxRect& area)
{
    const bool progress = m_mode == Mode::Progress;
    const int w = std::min(area.width - FromDIP(48), FromDIP(560));
    const int inPad = FromDIP(24);
    const int iw = w - 2 * inPad;
    dc.SetFont(ui::Font(ui::Type::Body));
    const int lineH = dc.GetTextExtent("Ag").y + FromDIP(5);
    std::vector<wxString> lines;
    int h;
    wxString elapsed, remaining, note;
    if (progress) {
        const wxArrayString parts = wxSplit(m_detail, '\t', '\0');
        elapsed = parts.size() > 0 ? parts[0] : wxString();
        remaining = parts.size() > 1 ? parts[1] : wxString();
        note = parts.size() > 2 ? parts[2] : wxString();
        dc.SetFont(ui::Font(ui::Type::Small));
        lines = wrap(dc, note, iw);
        dc.SetFont(ui::Font(ui::Type::Body));
        h = FromDIP(242) + int(lines.size()) * (dc.GetTextExtent("Ag").y + FromDIP(2));
    }
    else {
        lines = wrap(dc, m_body, iw);
        dc.SetFont(ui::Font(ui::Type::Display));
        h = inPad + dc.GetTextExtent("Ag").y + FromDIP(12) + int(lines.size()) * lineH + inPad;
        if (!m_action.empty()) h += FromDIP(50);
    }
    const int top = m_header.GetBottom() + FromDIP(8);
    wxRect card(area.x + (area.width - w) / 2, std::max(top, area.y + (area.height - h) / 2), w, h);
    dc.SetBrush(wxBrush(kCard));
    dc.SetPen(wxPen(m_error ? kMuteOn : kCardEdge));
    dc.DrawRoundedRectangle(card, FromDIP(16));
    const int ix = card.x + inPad;
    int y = card.y + FromDIP(20);

    if (progress) {
        wxGraphicsContext* gc = GcOf(dc);
        dc.SetFont(ui::Font(ui::Type::Caption));
        dc.SetTextForeground(kAccent);
        dc.DrawText("SEPARATING STEMS", ix, y);
        y += dc.GetTextExtent("Ag").y + FromDIP(6);
        dc.SetFont(ui::Font(ui::Type::Display));
        dc.SetTextForeground(kText);
        const wxString pct = wxString::Format("%d%%", int(m_progress * 100));
        const wxSize pe = dc.GetTextExtent(pct);
        wxString stage = m_stage.empty() ? wxString("Starting") : m_stage;
        if (dc.GetTextExtent(stage).x > iw - pe.x - FromDIP(16)) {
            dc.SetFont(ui::Font(ui::Type::Title));   // long first-use stage names drop a size
            const wxString ell = wxString::FromUTF8("\xE2\x80\xA6");
            while (stage.length() > 1 && dc.GetTextExtent(stage + ell).x > iw - pe.x - FromDIP(16)) stage.RemoveLast();
            if (stage != m_stage) stage += ell;
        }
        dc.DrawText(stage, ix, y);
        dc.SetFont(ui::Font(ui::Type::Display));
        dc.SetTextForeground(kAccent);
        dc.DrawText(pct, ix + iw - pe.x, y);
        y += pe.y + FromDIP(14);
        // bar: filled part + a soft leading glow so an early 0-2 % still reads as "working"
        const int bh = FromDIP(8);
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(kTrack));
        dc.DrawRoundedRectangle(wxRect(ix, y, iw, bh), bh / 2.0);
        const int fw = std::max(bh, int(iw * m_progress));
        if (gc) {
            const double gx = ix + fw;
            wxGraphicsGradientStops stops(ui::C(ui::pal::accent, 0), ui::C(ui::pal::accent, 0));
            stops.Add(ui::C(ui::pal::accentHi, 150), 0.6f);
            gc->SetBrush(gc->CreateLinearGradientBrush(std::max<double>(ix, gx - FromDIP(60)), 0, gx + FromDIP(40), 0, stops));
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->DrawRoundedRectangle(std::max<double>(ix, gx - FromDIP(60)), y, std::min<double>(FromDIP(100), ix + iw - std::max<double>(ix, gx - FromDIP(60))), bh, bh / 2.0);
        }
        dc.SetBrush(wxBrush(kAccent));
        dc.DrawRoundedRectangle(wxRect(ix, y, fw, bh), bh / 2.0);
        y += bh + FromDIP(18);
        // stems being made, guitar first, as color dots
        dc.SetFont(ui::Font(ui::Type::Small));
        int sx = ix;
        for (const auto& st : m_placeholder) {
            const wxString nm = DisplayName(st, m_placeholder.size());
            dc.SetBrush(wxBrush(StemColor(st)));
            dc.DrawCircle(sx + FromDIP(4), y + dc.GetTextExtent("Ag").y / 2, FromDIP(4));
            dc.SetTextForeground(st == "guitar" ? kText : ui::C(ui::pal::text2));
            dc.DrawText(nm, sx + FromDIP(12), y);
            sx += FromDIP(12) + dc.GetTextExtent(nm).x + FromDIP(14);
        }
        y += dc.GetTextExtent("Ag").y + FromDIP(18);
        // two stat columns
        const int colW = iw / 2;
        auto stat = [&](int x, const wxString& cap, const wxString& val) {
            dc.SetFont(ui::Font(ui::Type::Caption));
            dc.SetTextForeground(kDim);
            dc.DrawText(cap, x, y);
            dc.SetFont(ui::Font(ui::Type::Title));
            dc.SetTextForeground(kText);
            dc.DrawText(val, x, y + dc.GetTextExtent("Ag").y + FromDIP(6));
        };
        stat(ix, "ELAPSED", elapsed);
        stat(ix + colW, "REMAINING", remaining.empty() ? wxString::FromUTF8("\xE2\x80\x94") : remaining);
        y += FromDIP(64);
        dc.SetPen(wxPen(kCardEdge));
        dc.DrawLine(ix, y, ix + iw, y);
        y += FromDIP(12);
        dc.SetFont(ui::Font(ui::Type::Small));
        dc.SetTextForeground(kDim);
        const int sl = dc.GetTextExtent("Ag").y + FromDIP(2);
        for (const auto& l : lines) { dc.DrawText(l, ix, y); y += sl; }
        return;
    }
    dc.SetFont(ui::Font(ui::Type::Display));
    dc.SetTextForeground(m_error ? kMuteOn : kText);
    dc.DrawText(m_title, ix, y);
    y += dc.GetTextExtent("Ag").y + FromDIP(12);
    dc.SetFont(ui::Font(ui::Type::Body));
    dc.SetTextForeground(ui::C(ui::pal::text2));
    for (const auto& l : lines) { dc.DrawText(l, ix, y); y += lineH; }
    if (!m_action.empty()) {
        dc.SetFont(ui::Font(ui::Type::BodyStrong));
        const wxSize te = dc.GetTextExtent(m_action);
        m_actionRect = wxRect(ix, y + FromDIP(12), te.x + FromDIP(44), FromDIP(38));
        dc.SetBrush(wxBrush(kAccent));
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.DrawRoundedRectangle(m_actionRect, FromDIP(8));
        dc.SetTextForeground(ui::C(ui::pal::onAccent));
        dc.DrawText(m_action, m_actionRect.x + (m_actionRect.width - te.x) / 2,
                    m_actionRect.y + (m_actionRect.height - te.y) / 2);
    } else m_actionRect = wxRect();
}

// ---------------------------------------------------------------------------
// Interaction

StemMixerView::HitInfo StemMixerView::hitTest(wxPoint p) const
{
    if (m_mode == Mode::Message && !m_action.empty() && m_actionRect.Contains(p)) return {Hit::Action, -1};
    if (m_mode != Mode::Mixer || !m_mixer) return {};
    for (size_t i = 0; i < m_chips.size(); ++i) if (m_chips[i].rect.Contains(p)) return {Hit::Chip, int(i)};
    if (m_compare.Contains(p)) return {Hit::Compare, -1};
    if (m_reset.Contains(p)) return {Hit::Reset, -1};
    const int slack = FromDIP(6);
    for (size_t i = 0; i < m_rows.size(); ++i) {
        if (m_mute[i].Contains(p)) return {Hit::Mute, int(i)};
        if (m_solo[i].Contains(p)) return {Hit::Solo, int(i)};
        wxRect v = m_vol[i];
        v.Inflate(slack, slack);
        if (v.Contains(p)) return {Hit::Volume, int(i)};
        wxRect pn = m_pan[i];
        pn.Inflate(slack, slack);
        if (pn.Contains(p)) return {Hit::Pan, int(i)};
    }
    if (loopEdgeAt(p) >= 0) return {Hit::LoopEdge, loopEdgeAt(p)};
    for (size_t i = 0; i < m_rows.size(); ++i)
        if (m_lanes[i].Contains(p)) return {Hit::Lane, int(i)};
    if (m_ruler.Contains(p)) return {Hit::Ruler, 0};
    return {};
}

void StemMixerView::setVolumeFromX(int i, int x)
{
    const wxRect& v = m_vol[size_t(i)];
    float val = float(x - v.x) / float(std::max(1, v.width)) * StemMixer::kMaxVolume;
    val = std::clamp(val, 0.f, StemMixer::kMaxVolume);
    if (std::fabs(val - 1.f) < 0.03f) val = 1.f;                  // detent at unity
    m_mixer->setVolume(i, std::round(val * 100.f) / 100.f);
}

void StemMixerView::setPanFromX(int i, int x)
{
    const wxRect& p = m_pan[size_t(i)];
    float val = (float(x - p.x) / float(std::max(1, p.width))) * 2.f - 1.f;
    val = std::clamp(val, -1.f, 1.f);
    if (std::fabs(val) < 0.06f) val = 0.f;                        // detent at center
    m_mixer->setPan(i, std::round(val * 100.f) / 100.f);
}

void StemMixerView::changed()
{
    Refresh(false);
    if (onMixChanged) onMixChanged();
}

std::string StemMixerView::activePreset() const
{
    if (!m_mixer) return {};
    const std::string p = ActivePreset(*m_mixer);
    for (const auto& c : m_chips) if (c.id == p) return p;
    return {};
}

std::string StemMixerView::ActivePreset(const StemMixer& m)
{
    static const char* ids[] = {"full", "guitar-only", "guitar-up", "no-guitar", "no-vocals", "no-drums", "no-bass", "no-piano",
                                "no-other", "vocals-only", "rhythm"};
    for (const char* id : ids) {
        PresetState st;
        if (!PresetFor(id, m, st)) continue;
        bool match = true;
        for (int i = 0; i < m.stemCount() && match; ++i)
            match = m.volume(i) == st.volume[size_t(i)] && m.pan(i) == 0.f && m.mute(i) == st.mute[size_t(i)] &&
                    m.solo(i) == st.solo[size_t(i)];
        if (match) return id;
    }
    return {};
}

void StemMixerView::onMouse(wxMouseEvent& e)
{
    const wxPoint p = e.GetPosition();
    const HitInfo h = hitTest(p);
    auto seekTo = [&](int x) {
        if (!onSeek || m_lanes.empty()) return;
        onSeek(xToFrame(x));
    };

    const int64_t snapTol = m_lanes.empty() || !m_mixer
                                ? 0
                                : int64_t(double(FromDIP(8)) * double(viewEnd() - viewStart()) / std::max(1, m_lanes.front().width));
    auto snapped = [&](int x) {
        int64_t f = xToFrame(x);
        if (snapFrame && !e.AltDown()) f = snapFrame(f, snapTol);
        return f;
    };
    auto loopTo = [&](int64_t a, int64_t b, bool final) {
        if (b < a) std::swap(a, b);
        m_loopA = a;
        m_loopB = b;
        m_loopOn = true;
        Refresh(false);
        if (onLoopDrag) onLoopDrag(a, b, final);
    };

    if (e.GetEventType() == wxEVT_MOTION) {
        if (m_drag.what == Hit::Ruler && e.LeftIsDown()) {
            if (std::abs(p.x - m_dragStartX) > FromDIP(4)) m_dragMoved = true;
            if (m_dragMoved) loopTo(m_dragAnchor, snapped(p.x), false);
            return;
        }
        if (m_drag.what == Hit::LoopEdge && e.LeftIsDown()) {
            const int64_t f = snapped(p.x);
            int64_t a = m_loopA, b = m_loopB;
            if (m_edge == 0) a = f; else b = f;
            if (b < a) { std::swap(a, b); m_edge = 1 - m_edge; }   // dragged across the other edge
            loopTo(a, b, false);
            return;
        }
        if (m_drag.what != Hit::None && e.LeftIsDown()) {
            if (m_drag.what == Hit::Volume) { setVolumeFromX(m_drag.index, p.x); changed(); }
            else if (m_drag.what == Hit::Pan) { setPanFromX(m_drag.index, p.x); changed(); }
            else if (m_drag.what == Hit::Lane) seekTo(p.x);
            return;
        }
        if (h.what == Hit::LoopEdge) SetCursor(wxCursor(wxCURSOR_SIZEWE));
        else {
            const bool hand = h.what != Hit::None && h.what != Hit::Lane && h.what != Hit::Ruler;
            SetCursor(hand ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
        }
        return;
    }
    if (e.GetEventType() == wxEVT_LEFT_UP) {
        if (HasCapture()) ReleaseMouse();
        const HitInfo d = m_drag;
        m_drag = {};
        if (d.what == Hit::Ruler) {
            if (m_dragMoved && m_loopB > m_loopA) loopTo(m_loopA, m_loopB, true);
            else seekTo(m_dragStartX);
        } else if (d.what == Hit::LoopEdge) loopTo(m_loopA, m_loopB, true);
        if (d.what == Hit::Ruler || d.what == Hit::LoopEdge) { updateView(); Refresh(false); }
        return;
    }
    if (h.what == Hit::Action && e.GetEventType() == wxEVT_LEFT_DOWN) {
        if (onAction) CallAfter([this] { if (onAction) onAction(); });
        return;
    }
    if (!m_mixer || m_mode != Mode::Mixer) return;

    if (e.GetEventType() == wxEVT_MOUSEWHEEL) {
        const float dir = e.GetWheelRotation() > 0 ? 1.f : -1.f;
        if (h.what == Hit::Volume) {
            m_mixer->setVolume(h.index, std::clamp(std::round((m_mixer->volume(h.index) + 0.05f * dir) * 100.f) / 100.f, 0.f,
                                                   StemMixer::kMaxVolume));
            m_mixer->setCompareOriginal(false);
            changed();
        } else if (h.what == Hit::Pan) {
            m_mixer->setPan(h.index, std::clamp(std::round((m_mixer->pan(h.index) + 0.1f * dir) * 10.f) / 10.f, -1.f, 1.f));
            m_mixer->setCompareOriginal(false);
            changed();
        } else e.Skip();
        return;
    }

    const bool dclick = e.GetEventType() == wxEVT_LEFT_DCLICK;
    switch (h.what) {
    case Hit::Chip:
        ApplyPreset(*m_mixer, m_chips[size_t(h.index)].id);
        changed();
        break;
    case Hit::Compare:
        m_mixer->setCompareOriginal(!m_mixer->compareOriginal());
        changed();
        break;
    case Hit::Reset:
        m_mixer->resetMix();
        changed();
        break;
    case Hit::Mute:
        m_mixer->setMute(h.index, !m_mixer->mute(h.index));
        m_mixer->setCompareOriginal(false);
        changed();
        break;
    case Hit::Solo:
        if (e.ControlDown() || e.CmdDown()) {
            bool onlyThis = m_mixer->solo(h.index);
            for (int i = 0; i < m_mixer->stemCount(); ++i)
                if (i != h.index && m_mixer->solo(i)) onlyThis = false;
            for (int i = 0; i < m_mixer->stemCount(); ++i) m_mixer->setSolo(i, !onlyThis && i == h.index);
        } else m_mixer->setSolo(h.index, !m_mixer->solo(h.index));
        m_mixer->setCompareOriginal(false);
        changed();
        break;
    case Hit::Volume:
        m_mixer->setCompareOriginal(false);
        if (dclick) m_mixer->setVolume(h.index, 1.f);
        else { setVolumeFromX(h.index, p.x); m_drag = h; if (!HasCapture()) CaptureMouse(); }
        changed();
        break;
    case Hit::Pan:
        m_mixer->setCompareOriginal(false);
        if (dclick) m_mixer->setPan(h.index, 0.f);
        else { setPanFromX(h.index, p.x); m_drag = h; if (!HasCapture()) CaptureMouse(); }
        changed();
        break;
    case Hit::LoopEdge:
        m_edge = h.index;
        m_drag = h;
        if (!HasCapture()) CaptureMouse();
        break;
    case Hit::Ruler:
        m_drag = h;
        m_dragStartX = p.x;
        m_dragMoved = false;
        m_dragAnchor = snapped(p.x);
        if (!HasCapture()) CaptureMouse();
        break;
    case Hit::Lane:
        if (e.ShiftDown()) {   // Shift+drag on a lane: same as dragging on the ruler
            m_drag = {Hit::Ruler, 0};
            m_dragStartX = p.x;
            m_dragMoved = false;
            m_dragAnchor = snapped(p.x);
            if (!HasCapture()) CaptureMouse();
            break;
        }
        seekTo(p.x);
        m_drag = h;
        if (!HasCapture()) CaptureMouse();
        break;
    default:
        e.Skip();
    }
}

} // namespace rm
