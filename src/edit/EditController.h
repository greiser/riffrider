#pragma once
// Edit UI on the Practice tab. Owned by: edit piece.
//
//   EditBar        toolbar above the loop lane + waveform: Cut Copy Paste Delete Crop |
//                  Undo Redo History | Amplify Normalize Fade in / out | the selection
//                  (and "Loop it" / "Select loop" / link switch) | modified marker, Save
//   HistoryPanel   a History panel, as in desktop audio editors: one row per state, click to go back/forward,
//                  undo count and Clear; floats over the top right of the waveform
//   LevelControl   the level knob + dB value in the status strip under the waveform (a level
//                  knob, never over the waveform): drag for live gain of the selection (or the
//                  whole song), release to apply, click the value to type dB
//   EditController menus (Edit menu, File > Save / Save As / Export), shortcuts, dialogs
//                  (Amplify with live preview, Normalize, Save As / Export, overwrite
//                  confirmation), save prompts on close / open, error toasts.
#include "edit/AudioExport.h"
#include "edit/EditCore.h"

#include <wx/timer.h>
#include <wx/window.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

class wxMenu;
class wxMenuBar;
class wxDialog;
class wxTextCtrl;
class wxGraphicsContext;

namespace rm {

class Editor;
class MainFrame;
class EditController;

// Custom-drawn toolbar (one window, hit-tested items; never takes focus).
class EditBar : public wxWindow {
public:
    EditBar(wxWindow* parent, EditController* ctl, Editor* ed);
    bool AcceptsFocus() const override { return false; }
    bool AcceptsFocusFromKeyboard() const override { return false; }
    void refresh();
    void toast(const wxString& msg, bool error);   // transient message in the selection slot
    wxRect itemRect(int id) const;                 // client rect of an item (popover anchors)

    enum Id {
        Cut = 1, Copy, Paste, Delete, Crop, Undo, Redo, History, Amplify, Normalize, FadeIn, FadeOut,
        LoopSel, SelLoop, Link, Save, Status,
    };

private:
    struct Item { int id; wxString icon; wxString label; wxString tip; wxRect r; bool enabled = true; bool checked = false; int group = 0; };
    void layoutItems();
    void onPaint(wxPaintEvent&);
    void onMouse(wxMouseEvent&);
    int hit(const wxPoint& p) const;
    int textW(const wxFont& f, const wxString& s) const;
    mutable std::map<wxString, int> m_textW;

    EditController* m_ctl;
    Editor* m_ed;
    std::vector<Item> m_items;
    int m_hover = -1, m_press = -1;
    wxRect m_selRect;
    wxString m_toast;
    bool m_toastError = false;
    wxTimer m_toastTimer;
};

class HistoryPanel : public wxWindow {
public:
    HistoryPanel(wxWindow* parent, Editor* ed);
    void refresh();
    std::function<void()> onClose;

private:
    void onPaint(wxPaintEvent&);
    void onMouse(wxMouseEvent&);
    wxRect rowRect(int i) const;
    wxRect clearRect() const;
    wxRect closeRect() const;
    Editor* m_ed;
    int m_hover = -1;
    int m_scroll = 0;
};

// The Level control in the status strip under the waveform (an audio editor's level knob,
// moved so it never covers the waveform): "Level" + what it acts on (selection / whole song), a knob (drag
// up or right = louder, live preview, release applies Amplify as one undo step; Shift = fine) and
// the dB value (click to type: previews while typing, Enter applies, Esc cancels). It shows any
// level preview in progress, the Amplify dialog's included, and warns when peaks go over 0 dBFS.
class LevelControl : public wxWindow {
public:
    LevelControl(wxWindow* waveform, Editor* ed);
    void place();                 // into the waveform's status-strip slot
    void setValue(double db, bool preview);   // preview = drive the editor's live preview
    double value() const { return m_db; }     // shown gain (left; right in valueR)
    double valueR() const { return m_dbR; }
    wxString valueText() const;
    bool clipping() const;        // previewed peak above 0 dBFS
    bool AcceptsFocus() const override { return false; }
    wxRect knobRect() const;
    wxRect valueRect() const;
    wxString scopeText() const;   // what the level acts on: "selection" / "whole song" (also while clipping)
    // The value text as drawn: the largest of a few font sizes (and, last resort, without " dB")
    // whose text fits inside the value field with its padding. Paint and labelsFit() share it.
    struct ValueFit {
        wxString text;
        wxFont font;
        int width = 0, height = 0;
    };
    ValueFit fitValue(wxDC& dc) const;
    void beginType();
    wxTextCtrl* typeField() const { return m_edit; }
    // Every text the control draws fits inside its box (--edit-selftest checks it).
    bool labelsFit(wxString* why = nullptr) const;
    std::function<void(const wxString&)> onApplied;   // toast after a commit

private:
    void onPaint(wxPaintEvent&);
    void onMouse(wxMouseEvent&);
    void onPreview();
    void commitTyped();
    void cancelTyped();
    void updateTip();
    Editor* m_ed;
    double m_db = 0, m_dbR = 0;
    bool m_drag = false, m_hover = false, m_typing = false;
    int m_y0 = 0, m_x0 = 0;
    wxTextCtrl* m_edit = nullptr;
    // peak of the previewed range before the gain (for the clip warning)
    const void* m_peakAudio = nullptr;
    int64_t m_peakA = -1, m_peakB = -1;
    float m_peakL = 0, m_peakR = 0;
};

class EditController {
public:
    EditController(MainFrame* frame, Editor* ed);

    void populateMenus(wxMenuBar* bar);
    // Before closing the window / opening another file / Paste to New: offers to save unsaved edits.
    // true = go ahead (saved or discarded), false = the user canceled.
    bool confirmDiscard(const wxString& action);
    void setQuiet(bool q) { m_quiet = q; }

    // ---- commands (menus, toolbar, keys)
    void run(int barId);
    void cut(); void copy(); void paste(); void pasteToNew(); void del(); void crop(); void silence();
    void selectAll(); void deselect();
    void undo(); void redo();
    void amplifyDialog(double initialDb = 0, bool modeless = false, const double* rightDb = nullptr);   // rightDb: Link off, L / R differ
    void normalizeDialog(bool modeless = false);
    void fade(bool in, edit::FadeCurve c);
    void save();
    void saveAsDialog(bool exportCopy, bool modeless = false, const edit::ExportFormat* initial = nullptr);
    void toggleHistory(bool forceShow = false);
    void loopSelection();
    void selectLoop();
    void toggleLink();
    bool historyShown() const;

    // --edit-show
    bool showForScreenshot(const std::string& what);
    // Closes a dialog opened modeless (--edit-show, self-tests) as its Apply (true) or Cancel would.
    bool finishModeless(bool apply);

    Editor* editor() const { return m_ed; }
    EditBar* bar() const { return m_bar; }
    LevelControl* level() const { return m_level; }
    void report(bool ok, const wxString& what = wxString());   // toast the editor's error on failure

private:
    void onChanged();
    void updateMenus();
    void placeHistory();
    bool saveTo(const std::string& path, const edit::ExportFormat& f, bool changeDoc, bool selOnly);

    MainFrame* m_frame;
    Editor* m_ed;
    EditBar* m_bar = nullptr;
    HistoryPanel* m_history = nullptr;
    LevelControl* m_level = nullptr;
    wxMenu* m_editMenu = nullptr;
    wxMenu* m_fileMenu = nullptr;
    bool m_quiet = false;
    wxDialog* m_modeless = nullptr;
    wxString m_lastDir;
};

// Icon glyphs of the edit piece (24-unit grid), drawn with a graphics context.
void DrawEditIcon(wxGraphicsContext* gc, const wxString& name, double x, double y, double size, const wxColour& c);

} // namespace rm
