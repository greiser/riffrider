#include "stems/native/ModelStore.h"
#include "app/FileOps.h"
#include "app/AppContext.h"
#include "app/Env.h"
#include "app/Log.h"
#include "stems/StemCache.h"
#include "stems/native/TorchCheckpoint.h"

#include <wx/dir.h>
#include <wx/ffile.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/log.h>
#include <wx/stdpaths.h>
#include <wx/textfile.h>
#include <wx/utils.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <memory>

namespace rm::sep {
namespace {
wxString W(const std::string& s) { return wxString::FromUTF8(s); }
}

const std::vector<ModelSpec>& Models()
{
    static const std::vector<ModelSpec> models = [] {
        std::vector<ModelSpec> v;
        ModelSpec sw;
        sw.id = "bs_roformer_sw";
        sw.title = "BS-RoFormer SW (6 stems)";
        sw.author = "jarredou et al. (BS-RoFormer architecture: Lu et al., ByteDance 2023; code: lucidrains, ZFTurbo MSST)";
        sw.license = "No license file published with the weights; distributed publicly for free use by the "
                     "python-audio-separator / UVR community. Downloaded by the user from the public URL, never "
                     "redistributed by RiffRider.";
        sw.url = "https://github.com/nomadkaraoke/python-audio-separator/releases/download/model-configs/BS-Roformer-SW.ckpt";
        sw.fileName = "BS-Roformer-SW.ckpt";
        sw.bytes = 699412152ull;
        sw.sha256 = "24e7d35ee9c64415673d3fd33e06a67cac2c103c5df6267ba1576459c775916e";
        sw.stems = {"bass", "drums", "other", "vocals", "guitar", "piano"};
        sw.nfft = 2048;
        sw.hop = 512;
        sw.chunk = 588800;
        v.push_back(sw);

        ModelSpec vx;   // dedicated vocal model, blended into SW's vocals in Max quality
        vx.id = "bs_roformer_viperx1297";
        vx.title = "BS-RoFormer viperx 1297 (vocals)";
        vx.author = "viperx (Roman Solovyev's MSST training code); BS-RoFormer architecture: Lu et al. 2023";
        vx.license = "No license file published with the weights; distributed publicly for free use in the "
                     "UVR model repository. Downloaded by the user from the public URL, never redistributed by RiffRider.";
        vx.url = "https://github.com/TRvlvr/model_repo/releases/download/all_public_uvr_models/model_bs_roformer_ep_317_sdr_12.9755.ckpt";
        vx.fileName = "model_bs_roformer_ep_317_sdr_12.9755.ckpt";
        vx.bytes = 639331213ull;
        vx.sha256 = "5b84f37e8d444c8cb30c79d77f613a41c05868ff9c9ac6c7049c00aefae115aa";
        vx.stems = {"vocals"};
        vx.nfft = 2048;
        vx.hop = 441;
        vx.chunk = 352800;
        v.push_back(vx);
        return v;
    }();
    return models;
}

const ModelSpec* FindModel(const std::string& id)
{
    for (const auto& m : Models()) if (m.id == id) return &m;
    return nullptr;
}

namespace ModelStore {

std::string Dir(const ModelSpec& m)
{
    return (W(AppContext::Get().cacheDir()) + wxFILE_SEP_PATH + "models" + wxFILE_SEP_PATH + W(m.id)).utf8_string();
}

static std::string Shipped(const std::string& file)
{
    const wxFileName exe(wxStandardPaths::Get().GetExecutablePath());
    const wxString nextToExe = exe.GetPath() + wxFILE_SEP_PATH + "models" + wxFILE_SEP_PATH + W(file);
    if (wxFileExists(nextToExe)) return nextToExe.utf8_string();
#ifdef __WXOSX__
    const wxString res = wxStandardPaths::Get().GetResourcesDir() + "/models/" + W(file);
    if (wxFileExists(res)) return res.utf8_string();
#endif
#ifdef RIFFRIDER_SOURCE_DIR   // developer builds only (-DRIFFRIDER_DEV_PATHS=ON): the source tree
    wxFileName src(W(RIFFRIDER_SOURCE_DIR "/src/stems/models/") + W(file));
    src.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
    return src.GetFullPath().utf8_string();
#else
    return nextToExe.utf8_string();   // not there: the caller reports the missing file
#endif
}

std::string GraphSource(const ModelSpec& m) { return Shipped(m.id + ".onnx"); }
std::string RecipePath(const ModelSpec& m) { return Shipped(m.id + ".tensors.tsv"); }

std::string ModelPath(const ModelSpec& m) { return (W(Dir(m)) + wxFILE_SEP_PATH + W(m.id) + ".onnx").utf8_string(); }

static std::string CpuGraphSource(const ModelSpec& m) { return Shipped(m.id + ".cpu.onnx"); }

std::string CpuModelPath(const ModelSpec& m)
{
    const wxString p = W(Dir(m)) + wxFILE_SEP_PATH + W(m.id) + ".cpu.onnx";
    return wxFileExists(p) ? p.utf8_string() : ModelPath(m);
}

static wxString StampPath(const ModelSpec& m) { return W(Dir(m)) + wxFILE_SEP_PATH + "ready.txt"; }
static wxString WeightsPath(const ModelSpec& m) { return W(Dir(m)) + wxFILE_SEP_PATH + W(m.id) + ".weights"; }

struct Recipe {
    uint64_t bytes = 0;
    std::string sha256;
    struct Part { char kind = 'N'; float factor = 1.f; std::string key; };
    struct Entry { uint64_t offset = 0, length = 0; std::vector<int64_t> shape; std::vector<Part> parts; };
    std::vector<Entry> entries;
};

static bool ReadRecipe(const std::string& path, Recipe& r, std::string& err)
{
    wxLogNull quiet;
    wxTextFile f;
    if (!f.Open(W(path), wxConvUTF8)) { err = "cannot read " + path; return false; }
    for (wxString line = f.GetFirstLine(); !f.Eof() || !line.empty(); line = f.GetNextLine()) {
        if (line.empty()) { if (f.Eof()) break; continue; }
        if (line.StartsWith("#")) { if (f.Eof()) break; continue; }
        wxArrayString t = wxSplit(line, '\t', 0);
        if (t.size() == 2) {
            if (t[0] == "weights_bytes") r.bytes = std::strtoull(t[1].utf8_string().c_str(), nullptr, 10);
            else if (t[0] == "weights_sha256") r.sha256 = t[1].utf8_string();
        } else if (t.size() == 4) {
            Recipe::Entry e;
            e.offset = std::strtoull(t[0].utf8_string().c_str(), nullptr, 10);
            e.length = std::strtoull(t[1].utf8_string().c_str(), nullptr, 10);
            for (auto& d : wxSplit(t[2], ',', 0)) e.shape.push_back(std::strtoll(d.utf8_string().c_str(), nullptr, 10));
            for (auto& p : wxSplit(t[3], '|', 0)) {
                const std::string s = p.utf8_string();
                const size_t colon = s.find(':');
                if (colon == std::string::npos || colon == 0) { err = "bad recipe part " + s; return false; }
                Recipe::Part part;
                part.kind = s[0];
                if (part.kind == 'S') part.factor = float(std::strtod(s.substr(1, colon - 1).c_str(), nullptr));
                else if (part.kind != 'N' && part.kind != 'T') { err = "bad recipe part " + s; return false; }
                part.key = s.substr(colon + 1);
                e.parts.push_back(std::move(part));
            }
            r.entries.push_back(std::move(e));
        }
        if (f.Eof()) break;
    }
    if (!r.bytes || r.sha256.size() != 64 || r.entries.empty()) { err = "incomplete recipe " + path; return false; }
    std::sort(r.entries.begin(), r.entries.end(), [](const auto& a, const auto& b) { return a.offset < b.offset; });
    return true;
}

static std::string ReadStamp(const ModelSpec& m)
{
    wxLogNull quiet;
    wxFFile f(StampPath(m), "rb");
    wxString s;
    if (!f.IsOpened() || !f.ReadAll(&s, wxConvUTF8)) return {};
    return s.Trim().Trim(false).utf8_string();
}

// The shipped graph may change between app versions while the weights stay valid (same recipe hash):
// keep the prepared copy next to the weights in sync with the shipped one.
static void SyncGraph(const ModelSpec& m)
{
    static std::set<std::string> synced;   // once per run and model (UI thread and worker both call Ready)
    static std::mutex mutex;
    std::lock_guard<std::mutex> lk(mutex);
    if (synced.count(m.id) || !wxFileExists(W(ModelPath(m)))) return;
    synced.insert(m.id);
    const std::pair<std::string, wxString> graphs[] = {
        {GraphSource(m), W(ModelPath(m))},
        {CpuGraphSource(m), W(Dir(m)) + wxFILE_SEP_PATH + W(m.id) + ".cpu.onnx"},
        {Shipped(m.id + ".listen.cpu.onnx"), W(Dir(m)) + wxFILE_SEP_PATH + W(m.id) + ".listen.cpu.onnx"}};
    for (const auto& [srcU, dst] : graphs) {
        const wxString src = W(srcU);
        if (!wxFileExists(src)) continue;
        if (wxFileExists(dst) && wxFileName::GetSize(src) == wxFileName::GetSize(dst) &&
            HashFileSha256(src.utf8_string()) == HashFileSha256(dst.utf8_string()))
            continue;
        wxCopyFile(src, dst, true);
    }
}

std::string VariantModelPath(const ModelSpec& m, const std::string& variant)
{
    SyncGraph(m);
    const wxString p = W(Dir(m)) + wxFILE_SEP_PATH + W(m.id) + "." + W(variant) + ".onnx";
    return wxFileExists(p) ? p.utf8_string() : std::string();
}

bool Ready(const ModelSpec& m)
{
    SyncGraph(m);
    Recipe r;
    std::string err;
    if (!ReadRecipe(RecipePath(m), r, err)) return false;
    if (!wxFileExists(W(ModelPath(m))) || !wxFileExists(WeightsPath(m))) return false;
    const wxULongLong sz = wxFileName::GetSize(WeightsPath(m));
    if (sz == wxInvalidSize || sz.GetValue() != r.bytes) return false;
    return ReadStamp(m) == r.sha256;   // written only after the weights hash was verified
}

std::string DownloadPath(const ModelSpec& m) { return (W(Dir(m)) + wxFILE_SEP_PATH + W(m.fileName)).utf8_string(); }

std::string FindLocalCheckpoint(const ModelSpec& m)
{
    std::vector<wxString> cands = {W(DownloadPath(m))};
    wxString env;
    if (env = AppEnv("MODEL_DIR"); !env.empty()) {
        cands.push_back(env + wxFILE_SEP_PATH + W(m.fileName));
        cands.push_back(env + wxFILE_SEP_PATH + W(m.id) + wxFILE_SEP_PATH + W(m.fileName));
    }
    const wxString deps = W(AppContext::Get().depsDir());
    if (!deps.empty())
        cands.push_back(deps + wxFILE_SEP_PATH + "models" + wxFILE_SEP_PATH + "sep" + wxFILE_SEP_PATH + W(m.id) +
                        wxFILE_SEP_PATH + W(m.fileName));
    for (const auto& c : cands) {
        if (!wxFileExists(c)) continue;
        const wxULongLong sz = wxFileName::GetSize(c);
        if (sz != wxInvalidSize && sz.GetValue() == m.bytes) return c.utf8_string();
    }
    return {};
}

bool Prepare(const ModelSpec& m, const std::string& checkpoint, const Progress& progress,
             const std::atomic<bool>& cancel, std::string& error)
{
    if (Ready(m)) return true;
    const wxString dir = W(Dir(m));
    if (!wxDirExists(dir) && !wxFileName::Mkdir(dir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL)) {
        error = "cannot create " + dir.utf8_string();
        return false;
    }
    Recipe recipe;
    if (!ReadRecipe(RecipePath(m), recipe, error)) return false;

    // 1. The checkpoint must be exactly the file the model author published.
    if (progress) progress(0.0, "Verifying model download");
    const std::string sha = HashFileSha256(checkpoint, &cancel);
    if (cancel) { error = "canceled"; return false; }
    if (sha != m.sha256) {
        error = "model file checksum mismatch (" + checkpoint + "): expected " + m.sha256 + ", got " +
                (sha.empty() ? std::string("unreadable") : sha);
        if (W(checkpoint).StartsWith(dir)) RemoveFileIfExists(W(checkpoint));   // corrupt download: fetch again next time
        return false;
    }
    Log("stems: model checkpoint %s verified (sha256 %s)", checkpoint.c_str(), sha.c_str());

    // 2. Rebuild the ONNX external weights from it.
    const wxString tmp = WeightsPath(m) + ".tmp";
    {
        // Order matters: the checksum above comes first, so the reader below only ever sees the published file.
        TorchCheckpoint ck;   // scoped: the checkpoint file must be closed before it can be deleted below
        if (!ck.open(checkpoint)) { error = "cannot read model checkpoint: " + ck.error(); return false; }
        wxFFile out(tmp, "wb");
        if (!out.IsOpened()) { error = "cannot write " + tmp.utf8_string(); return false; }
        Sha256Stream hash;
        uint64_t pos = 0;
        std::vector<float> buf, part;
        const std::vector<uint8_t> zeros(4096, 0);
        size_t done = 0;
        for (const auto& e : recipe.entries) {
            if (cancel) { out.Close(); RemoveFileIfExists(tmp); error = "canceled"; return false; }
            buf.clear();
            for (const auto& p : e.parts) {
                auto it = ck.tensors().find(p.key);
                if (it == ck.tensors().end()) { out.Close(); RemoveFileIfExists(tmp); error = "checkpoint has no tensor " + p.key; return false; }
                if (!ck.readFloat32(it->second, part)) { out.Close(); RemoveFileIfExists(tmp); error = ck.error(); return false; }
                if (p.kind == 'T') {
                    const auto& sh = it->second.shape;
                    if (sh.size() != 2) { out.Close(); RemoveFileIfExists(tmp); error = "transpose of non-2-D " + p.key; return false; }
                    const size_t rows = size_t(sh[0]), cols = size_t(sh[1]);
                    const size_t base = buf.size();
                    buf.resize(base + rows * cols);
                    for (size_t r = 0; r < rows; ++r)
                        for (size_t c = 0; c < cols; ++c) buf[base + c * rows + r] = part[r * cols + c];
                } else if (p.kind == 'S') {
                    for (float& x : part) x *= p.factor;
                    buf.insert(buf.end(), part.begin(), part.end());
                } else {
                    buf.insert(buf.end(), part.begin(), part.end());
                }
            }
            if (buf.size() * 4 != e.length) {
                out.Close(); RemoveFileIfExists(tmp);
                error = "recipe size mismatch at offset " + std::to_string(e.offset);
                return false;
            }
            while (pos < e.offset) {   // alignment padding
                const size_t n = size_t(std::min<uint64_t>(zeros.size(), e.offset - pos));
                out.Write(zeros.data(), n);
                hash.update(zeros.data(), n);
                pos += n;
            }
            out.Write(buf.data(), buf.size() * 4);
            hash.update(buf.data(), buf.size() * 4);
            pos += buf.size() * 4;
            if (progress && (++done % 8 == 0)) progress(double(done) / double(recipe.entries.size()), "Preparing model");
        }
        while (pos < recipe.bytes) {
            const size_t n = size_t(std::min<uint64_t>(zeros.size(), recipe.bytes - pos));
            out.Write(zeros.data(), n);
            hash.update(zeros.data(), n);
            pos += n;
        }
        // Error() before Close(): asking a closed wxFFile asserts (a dialog in Debug builds).
        if (out.Error() || !out.Close()) { RemoveFileIfExists(tmp); error = "write error " + tmp.utf8_string(); return false; }
        const std::string got = hash.hex();
        if (got != recipe.sha256) {
            RemoveFileIfExists(tmp);
            error = "rebuilt weights do not match the recipe checksum (expected " + recipe.sha256 + ", got " + got + ")";
            return false;
        }
    }
    if (!MoveFileOver(tmp, WeightsPath(m))) { error = "cannot rename " + tmp.utf8_string(); return false; }
    if (!wxCopyFile(W(GraphSource(m)), W(ModelPath(m)), true)) {
        error = "cannot copy the model graph " + GraphSource(m);
        return false;
    }
    if (wxFileExists(W(CpuGraphSource(m))))
        wxCopyFile(W(CpuGraphSource(m)), W(Dir(m)) + wxFILE_SEP_PATH + W(m.id) + ".cpu.onnx", true);
    {
        wxFFile st(StampPath(m), "wb");
        st.Write(wxString(recipe.sha256 + "\n"), wxConvUTF8);
    }
    Log("stems: model %s prepared in %s (weights sha256 %s verified)", m.id.c_str(), dir.utf8_str().data(),
        recipe.sha256.c_str());
    if (W(checkpoint).StartsWith(dir)) RemoveFileIfExists(W(checkpoint));   // the download is no longer needed
    return true;
}

bool Delete(const ModelSpec& m)
{
    const wxString dir = W(Dir(m));
    if (!wxDirExists(dir)) return true;
    return wxFileName::Rmdir(dir, wxPATH_RMDIR_RECURSIVE);
}

} // namespace ModelStore
} // namespace rm::sep
