#include "audio/AudioDecoder.h"
#include "app/FileOps.h"
#include "app/Env.h"
#include "app/Log.h"

#include <miniaudio.h>

#include <wx/filename.h>
#include <wx/utils.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace rm {
namespace {

std::wstring Widen(const std::string& s) { return wxString::FromUTF8(s).ToStdWstring(); }

bool DecodeWithMiniaudio(const std::string& path, AudioData& out, std::string& err)
{
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, kChannels, kEngineSampleRate);
    ma_decoder dec;
#ifdef _WIN32
    ma_result r = ma_decoder_init_file_w(Widen(path).c_str(), &cfg, &dec);
#else
    ma_result r = ma_decoder_init_file(path.c_str(), &cfg, &dec);
#endif
    if (r != MA_SUCCESS) { err = std::string("miniaudio: ") + ma_result_description(r); return false; }

    ma_uint64 total = 0;
    if (ma_decoder_get_length_in_pcm_frames(&dec, &total) != MA_SUCCESS) total = 0;
    out.samples.clear();
    out.samples.reserve(size_t(total ? total : kEngineSampleRate * 240) * kChannels);

    const ma_uint64 chunk = 65536;
    std::vector<float> buf(size_t(chunk) * kChannels);
    for (;;) {
        ma_uint64 got = 0;
        r = ma_decoder_read_pcm_frames(&dec, buf.data(), chunk, &got);
        out.samples.insert(out.samples.end(), buf.begin(), buf.begin() + size_t(got) * kChannels);
        if (r != MA_SUCCESS || got < chunk) break;
    }
    ma_decoder_uninit(&dec);
    out.sampleRate = kEngineSampleRate;
    out.channels = kChannels;
    if (out.samples.empty()) { err = "miniaudio: decoded 0 frames"; return false; }
    return true;
}

bool DecodeWithFfmpeg(const std::string& path, AudioData& out, std::string& err)
{
    // An absolute path (see FindFfmpeg): a bare "ffmpeg" would also be looked for in the current folder.
    const wxString ffmpeg = wxString::FromUTF8(FindFfmpeg());
    if (ffmpeg.empty()) { err = "this file type needs ffmpeg, which was not found"; return false; }
    wxString tmp = wxFileName::CreateTempFileName("riffrider_dec");
    if (tmp.empty()) { err = "cannot create temp file"; return false; }
    RemoveFileIfExists(tmp);
    tmp += ".wav";
    wxString cmd = wxString::Format("\"%s\" -hide_banner -loglevel error -nostdin -y -i \"%s\" -vn -ac 2 -ar %d -c:a pcm_f32le \"%s\"",
                                    ffmpeg, wxString::FromUTF8(path), kEngineSampleRate, tmp);
    wxArrayString outLines, errLines;
    long rc = wxExecute(cmd, outLines, errLines, wxEXEC_SYNC | wxEXEC_HIDE_CONSOLE | wxEXEC_NODISABLE);
    bool ok = rc == 0 && wxFileExists(tmp);
    if (ok) ok = DecodeWithMiniaudio(tmp.utf8_string(), out, err);
    else {
        err = "ffmpeg failed (rc=" + std::to_string(rc) + ")";
        if (!errLines.empty()) err += ": " + errLines[0].utf8_string();
    }
    RemoveFileIfExists(tmp);
    return ok;
}

} // namespace

DecodeResult DecodeAudioFile(const std::string& pathUtf8)
{
    DecodeResult res;
    auto data = std::make_shared<AudioData>();
    data->sourcePath = pathUtf8;
    if (!wxFileExists(wxString::FromUTF8(pathUtf8))) { res.error = "file not found: " + pathUtf8; return res; }

    std::string err1;
    if (DecodeWithMiniaudio(pathUtf8, *data, err1)) { res.audio = data; return res; }
    Log("decode: %s; trying ffmpeg", err1.c_str());
    std::string err2;
    if (DecodeWithFfmpeg(pathUtf8, *data, err2)) { res.audio = data; res.usedFfmpeg = true; return res; }
    res.error = err1 + " / " + err2;
    return res;
}

bool WriteWavFile(const std::string& pathUtf8, const float* interleaved, int64_t frames,
                  int sampleRate, int channels, bool asFloat)
{
    ma_encoder_config cfg = ma_encoder_config_init(ma_encoding_format_wav,
                                                   asFloat ? ma_format_f32 : ma_format_s16,
                                                   ma_uint32(channels), ma_uint32(sampleRate));
    ma_encoder enc;
#ifdef _WIN32
    if (ma_encoder_init_file_w(Widen(pathUtf8).c_str(), &cfg, &enc) != MA_SUCCESS) return false;
#else
    if (ma_encoder_init_file(pathUtf8.c_str(), &cfg, &enc) != MA_SUCCESS) return false;
#endif
    bool ok = true;
    if (asFloat) {
        ok = ma_encoder_write_pcm_frames(&enc, interleaved, ma_uint64(frames), nullptr) == MA_SUCCESS;
    } else {
        std::vector<int16_t> tmp(size_t(65536) * channels);
        for (int64_t done = 0; done < frames && ok;) {
            int64_t n = std::min<int64_t>(65536, frames - done);
            for (int64_t i = 0; i < n * channels; ++i) {
                float v = std::clamp(interleaved[done * channels + i], -1.0f, 1.0f);
                tmp[size_t(i)] = int16_t(std::lrint(v * 32767.0f));
            }
            ok = ma_encoder_write_pcm_frames(&enc, tmp.data(), ma_uint64(n), nullptr) == MA_SUCCESS;
            done += n;
        }
    }
    ma_encoder_uninit(&enc);
    // A full disk can fail only when the file is closed (buffered writes report success), which the
    // encoder does not pass on: check the length, so no caller takes a header-only file for audio.
    if (ok) {
        const wxULongLong want = wxULongLong(uint64_t(frames) * uint64_t(channels) * (asFloat ? 4u : 2u));
        const wxULongLong got = wxFileName::GetSize(wxString::FromUTF8(pathUtf8));
        ok = got != wxInvalidSize && got >= want;
    }
    if (!ok) RemoveFileIfExists(wxString::FromUTF8(pathUtf8));
    return ok;
}

} // namespace rm
