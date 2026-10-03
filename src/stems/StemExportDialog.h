#pragma once
// "Export stems" dialog. Owned by: stems piece.
//
// Pick stems (check boxes + quick picks: Guitar only / Everything but guitar / All), one file per
// stem or combined into one file, flat or as mixed (volume / pan / mute), whole song or the current
// loop, optionally at the practice speed and pitch, format (WAV 16 / 24 / 32-bit float, FLAC 16 / 24,
// MP3 via ffmpeg), folder and name; then a progress bar with Cancel and "Show in folder".
// The work is StemExportJob (stems/StemExport.h) on worker threads.
#include "stems/StemExport.h"

#include <wx/dialog.h>
#include <wx/timer.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

class wxTextCtrl;

namespace rm {

class StemsPanel;
namespace ui { class Button; class Caption; class Segmented; class Switch; }

class StemExportDialog : public wxDialog {
public:
    // Settings the dialog opens with (CLI / last use). Unset fields use the defaults.
    struct Initial {
        std::optional<std::vector<std::string>> stems;   // stem names
        std::optional<bool> combined, applyMix, loop, applySpeed, avoidClip;
        std::optional<ExportFormat> format;
        std::optional<std::string> outDir, baseName;
    };

    StemExportDialog(wxWindow* parent, StemsPanel& panel, const Initial& init = {});
    ~StemExportDialog() override;

    // Current choices as export options (folder / name included).
    StemExportOptions options() const;
    const StemMixSnapshot& snapshot() const { return m_snap; }
    bool exporting() const { return m_job.running(); }
    const StemExportResult& lastResult() const { return m_job.result(); }
    void startExport();
    // Test hooks (CLI): the same as the user flipping the control / pressing Close, Cancel or X.
    void setApplySpeed(bool on);
    void setFormat(ExportFormat f);
    void requestClose();
    void showInFolder();
    const std::string& lastFile() const { return m_lastFile; }
    // Empty when every visible control fits inside the dialog; otherwise what is cut off.
    std::string layoutProblems() const;

private:
    class StemPicker;
    class ProgressBar;
    class FileList;

    void build(const Initial& init);
    void refresh();                        // enable states, labels, preview
    void applyQuickPick(const std::string& id);
    std::string activeQuickPick() const;
    void pollJob();
    void finishJob();
    void ensureFits();
    ExportFormat format() const;
    void onClose();

    StemsPanel& m_panel;
    StemMixSnapshot m_snap;
    std::vector<bool> m_sel;
    int64_t m_loopA = 0, m_loopB = 0;
    double m_speed = 1.0, m_pitch = 0.0;
    StretchConfig m_stretch;
    bool m_hasFfmpeg = false;

    StemPicker* m_picker = nullptr;
    std::vector<std::pair<std::string, ui::Button*>> m_quick;
    ui::Segmented* m_mode = nullptr;
    ui::Switch* m_applyMix = nullptr;
    ui::Segmented* m_range = nullptr;
    ui::Switch* m_applySpeed = nullptr;
    ui::Caption* m_speedNote = nullptr;
    ui::Segmented* m_container = nullptr;
    ui::Segmented* m_depthWav = nullptr;
    ui::Segmented* m_depthFlac = nullptr;
    ui::Caption* m_formatNote = nullptr;
    ui::Caption* m_clipNote = nullptr;
    ui::Switch* m_avoidClip = nullptr;
    std::string m_peakKey;
    double m_peak = 0;
    wxTextCtrl* m_folder = nullptr;
    wxTextCtrl* m_name = nullptr;
    ui::Caption* m_summary = nullptr;
    FileList* m_files = nullptr;
    std::string m_doneKey;                 // options key of the last finished export (list shows what was saved)
    std::vector<std::string> m_saved;      // file names written by it
    double m_savedBytes = 0;
    std::string optionsKey(const StemExportOptions& o) const;
    ProgressBar* m_progress = nullptr;
    ui::Caption* m_status = nullptr;
    ui::Button* m_showFolder = nullptr;
    ui::Button* m_cancel = nullptr;
    ui::Button* m_export = nullptr;

    StemExportJob m_job;
    wxTimer m_timer;
    std::string m_lastFile;
};

} // namespace rm
