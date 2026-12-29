#include "editor.h"
#include "plugin.h"

#include "vstgui/lib/ccolor.h"
#include "vstgui/lib/cclipboard.h"
#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/cfont.h"
#include "vstgui/lib/cframe.h"
#include "vstgui/lib/cgradient.h"
#include "vstgui/lib/cgraphicspath.h"
#include "vstgui/lib/cview.h"
#include "vstgui/lib/events.h"
#if LINUX
#include "vstgui/lib/platform/linux/linuxfactory.h"
#include "vstgui/lib/platform/platform_x11.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace VSTGUI;

namespace Steinberg {
namespace Vst {

namespace {

constexpr double kW = 460.0;
constexpr double kH = 500.0;
ViewRect kInitialRect{0, 0, static_cast<int32>(kW), static_cast<int32>(kH)};

uint64_t nowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

CColor col(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) { return CColor(r, g, b, a); }

CColor dim(const CColor& c, double a) {
    return CColor(c.red, c.green, c.blue, static_cast<uint8_t>(std::max(0.0, std::min(255.0, c.alpha * a))));
}

void fillPath(CDrawContext* ctx, CGraphicsPath* path, const CColor& c) {
    if (!path) return;
    ctx->setFillColor(c);
    ctx->drawGraphicsPath(path, CDrawContext::kPathFilled);
}

void strokePath(CDrawContext* ctx, CGraphicsPath* path, const CColor& c, CCoord width) {
    if (!path) return;
    ctx->setFrameColor(c);
    ctx->setLineWidth(width);
    ctx->drawGraphicsPath(path, CDrawContext::kPathStroked);
}

void fillRound(CDrawContext* ctx, const CRect& r, CCoord rad, const CColor& c) {
    CGraphicsPath* p = ctx->createRoundRectGraphicsPath(r, rad);
    fillPath(ctx, p, c);
    if (p) p->forget();
}

void strokeRound(CDrawContext* ctx, const CRect& r, CCoord rad, const CColor& c, CCoord width) {
    CGraphicsPath* p = ctx->createRoundRectGraphicsPath(r, rad);
    strokePath(ctx, p, c, width);
    if (p) p->forget();
}

void fillRoundGradient(CDrawContext* ctx, const CRect& r, CCoord rad, const CColor& c1,
                       const CColor& c2, bool vertical) {
    CGraphicsPath* p = ctx->createRoundRectGraphicsPath(r, rad);
    if (!p) return;
    CGradient* g = CGradient::create(0.0, 1.0, c1, c2);
    if (g) {
        const CPoint a = vertical ? CPoint(r.left, r.top) : CPoint(r.left, r.top);
        const CPoint b = vertical ? CPoint(r.left, r.bottom) : CPoint(r.right, r.top);
        ctx->fillLinearGradient(p, *g, a, b);
        g->forget();
    }
    p->forget();
}

void fillCircleRadial(CDrawContext* ctx, const CPoint& center, CCoord radius, const CColor& c1,
                      const CColor& c2, const CPoint& offset) {
    CGraphicsPath* p = ctx->createGraphicsPath();
    if (!p) return;
    p->addEllipse(CRect(center.x - radius, center.y - radius, center.x + radius, center.y + radius));
    CGradient* g = CGradient::create(0.0, 1.0, c1, c2);
    if (g) {
        ctx->fillRadialGradient(p, *g, center, radius, offset);
        g->forget();
    }
    p->forget();
}

void fillCircleLinear(CDrawContext* ctx, const CPoint& center, CCoord radius, const CColor& c1,
                      const CColor& c2) {
    CGraphicsPath* p = ctx->createGraphicsPath();
    if (!p) return;
    p->addEllipse(CRect(center.x - radius, center.y - radius, center.x + radius, center.y + radius));
    CGradient* g = CGradient::create(0.0, 1.0, c1, c2);
    if (g) {
        ctx->fillLinearGradient(p, *g, CPoint(center.x - radius, center.y - radius),
                                CPoint(center.x + radius, center.y + radius));
        g->forget();
    }
    p->forget();
}

void drawPolyline(CDrawContext* ctx, const std::vector<CPoint>& pts, const CColor& c, CCoord width) {
    ctx->setFrameColor(c);
    ctx->setLineWidth(width);
    for (size_t i = 0; i + 1 < pts.size(); ++i)
        ctx->drawLine(LinePair(pts[i], pts[i + 1]));
}

size_t utf8Len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c >> 5) == 0x6) return 2;
    if ((c >> 4) == 0xe) return 3;
    if ((c >> 3) == 0x1e) return 4;
    return 1;
}

std::string encodeUtf8(char32_t cp) {
    std::string s;
    if (cp <= 0x7f) s.push_back(static_cast<char>(cp));
    else if (cp <= 0x7ff) {
        s.push_back(static_cast<char>(0xc0 | (cp >> 6)));
        s.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if (cp <= 0xffff) {
        s.push_back(static_cast<char>(0xe0 | (cp >> 12)));
        s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        s.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if (cp <= 0x10ffff) {
        s.push_back(static_cast<char>(0xf0 | (cp >> 18)));
        s.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
        s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        s.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    }
    return s;
}

// VSTGUI/Win32 delivers WM_KEYDOWN characters via MapVirtualKey and lowercases
// ASCII letters; Shift is only available in the modifiers. Reconstruct the
// typed character here (letters in either case, shifted digits/symbols and
// Cyrillic) and accept every printable key regardless of its VirtualKey value.
char32_t applyShiftToTyped(char32_t c, bool shift) {
    // Normalize Latin/Cyrillic letters to lower case first, then apply Shift.
    if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
    if (c >= 0x0410 && c <= 0x042F) c = c - 0x0410 + 0x0430;
    if (shift) {
        if (c >= 'a' && c <= 'z') return c - 'a' + 'A';
        if (c >= 0x0430 && c <= 0x044F) return c - 0x0430 + 0x0410;
        switch (c) {
            case '1': return '!'; case '2': return '@'; case '3': return '#';
            case '4': return '$'; case '5': return '%'; case '6': return '^';
            case '7': return '&'; case '8': return '*'; case '9': return '(';
            case '0': return ')'; case '-': return '_'; case '=': return '+';
            case '[': return '{'; case ']': return '}'; case '\\': return '|';
            case ';': return ':'; case '\'': return '"'; case ',': return '<';
            case '.': return '>'; case '/': return '?'; case '`': return '~';
            default: break;
        }
    }
    return c;
}

bool typedCharacter(const KeyboardEvent& event, char32_t& out) {
    if (event.modifiers.has(ModifierKey::Control) || event.modifiers.has(ModifierKey::Alt))
        return false;
    if (event.virt == VirtualKey::Space) {
        out = ' ';
        return true;
    }
    // Keys handled as editing/navigation/controls must not insert anything even
    // if a platform maps a stray character to them.
    switch (event.virt) {
        case VirtualKey::Back: case VirtualKey::Delete: case VirtualKey::Tab:
        case VirtualKey::Return: case VirtualKey::Enter: case VirtualKey::Escape:
        case VirtualKey::Left: case VirtualKey::Right: case VirtualKey::Up: case VirtualKey::Down:
        case VirtualKey::Home: case VirtualKey::End: case VirtualKey::PageUp: case VirtualKey::PageDown:
        case VirtualKey::Insert: case VirtualKey::ShiftModifier:
        case VirtualKey::ControlModifier: case VirtualKey::AltModifier:
        case VirtualKey::F1: case VirtualKey::F2: case VirtualKey::F3: case VirtualKey::F4:
        case VirtualKey::F5: case VirtualKey::F6: case VirtualKey::F7: case VirtualKey::F8:
        case VirtualKey::F9: case VirtualKey::F10: case VirtualKey::F11: case VirtualKey::F12:
            return false;
        default: break;
    }
    const bool shift = event.modifiers.has(ModifierKey::Shift);
    // The '=' key is the one printable key VSTGUI gives a dedicated VirtualKey;
    // derive both '=' and '+' directly from the physical key.
    if (event.virt == VirtualKey::Equals) {
        out = shift ? '+' : '=';
        return true;
    }
    char32_t c = event.character;
    if (c < 32 || c == 127) return false;
    out = applyShiftToTyped(c, shift);
    return true;
}

size_t prevChar(const std::string& s, size_t pos) {
    if (pos == 0) return 0;
    --pos;
    while (pos > 0 && (static_cast<unsigned char>(s[pos]) & 0xc0) == 0x80) --pos;
    return pos;
}
size_t nextChar(const std::string& s, size_t pos) {
    if (pos >= s.size()) return s.size();
    size_t n = utf8Len(static_cast<unsigned char>(s[pos]));
    return std::min(s.size(), pos + n);
}

std::string fmtHit(double ms) {
    char buf[32];
    const int v = static_cast<int>(std::llround(ms));
    if (v > 0) std::snprintf(buf, sizeof(buf), "+%d ms", v);
    else std::snprintf(buf, sizeof(buf), "%d ms", v);
    return buf;
}

const char* presetDisplayName(const std::vector<Preset>& presets, const std::string& id) {
    for (const auto& p : presets)
        if (p.id == id) return p.name.c_str();
    return nullptr;
}

bool sameVisible(const vox::LemOptions& a, const vox::LemOptions& b) {
    auto near = [](double x, double y) { return std::abs(x - y) < 1e-9; };
    return near(a.accent, b.accent) && near(a.glideMs, b.glideMs) &&
           near(a.vibratoRateHz, b.vibratoRateHz) && near(a.vibratoDepthCents, b.vibratoDepthCents) &&
           near(a.microCents, b.microCents) && near(a.hitOffsetMs, b.hitOffsetMs) &&
           near(a.consonantLeadMs, b.consonantLeadMs) && a.eq == b.eq && a.perf == b.perf &&
           a.protectConsonants == b.protectConsonants;
}

ParamID knobParamTag(int i) {
    switch (i) {
        case 0: return kParamAccent;
        case 1: return kParamGlide;
        case 2: return kParamVibratoRate;
        case 3: return kParamVibratoDepth;
        default: return kParamMicro;
    }
}

ParamID sliderParamTag(int which) {
    return which == 0 ? kParamVocalHit : kParamConsonantLead;
}

ParamID toggleParamTag(int i) {
    if (i == 0) return kParamEq;
    if (i == 1) return kParamPerf;
    return kParamProtectConsonants;
}

std::string snapshotOptions(const vox::LemOptions& o) {
    vox::LemSessionState st;
    st.version = 1;
    st.options = o;
    return vox::serializeLemSessionState(st);
}

}  // namespace

// ============================================================================
class PedalView : public CView {
public:
    explicit PedalView(const CRect& size, EuroFriendLem* plugin);
    ~PedalView() override;

    void syncFromModel(bool force);
    void onTimer();
    bool locked() const { return plugin_ && plugin_->isPlaying(); }
    void openSaveModal();
    void openRenameModal(int index);
    void openDeleteModal(int index);
    void commitNameModal();
    void commitDeleteModal();
    void refreshPresetState(bool optionsMayChange);
    void cancelDragForLock();

    void draw(CDrawContext* ctx) override;
    void onMouseDownEvent(MouseDownEvent& event) override;
    void onMouseMoveEvent(MouseMoveEvent& event) override;
    void onMouseUpEvent(MouseUpEvent& event) override;
    void onMouseCancelEvent(MouseCancelEvent& event) override;
    void onMouseWheelEvent(MouseWheelEvent& event) override;
    void onKeyboardEvent(KeyboardEvent& event) override;

private:
    enum class Drag { None, Text, Knob, SliderHit, SliderLead };
    enum class Modal { None, Save, Load, Help, Rename, ConfirmDelete };

    EuroFriendLem* plugin_;
    CFontDesc* fontUi_ = nullptr;
    CFontDesc* fontSmall_ = nullptr;
    CFontDesc* fontBold_ = nullptr;
    CFontDesc* fontText_ = nullptr;

    std::string text_;
    vox::LemOptions options_;
    std::string presetId_;
    std::vector<Preset> presets_;
    uint64_t lastRevision_ = ~0ull;
    ParamID activeEditTag_ = 0;
    bool wasLocked_ = false;

    int activeTab_ = 0;
    bool presetMenuOpen_ = false;
    int presetMenuScroll_ = 0;
    int hoveredPreset_ = -1;

    std::vector<std::string> textHist_;
    int textHistIdx_ = 0;
    uint64_t lastTextEditMs_ = 0;
    int lastTextEditKind_ = 0;

    std::vector<std::string> synthHist_;
    int synthHistIdx_ = 0;

    size_t caret_ = 0;
    size_t anchor_ = 0;
    bool textFocused_ = false;
    Drag drag_ = Drag::None;
    int dragKnob_ = -1;
    double dragStartY_ = 0.0;
    double dragStartValue_ = 0.0;
    // Playback highlight in the text editor: drawn as an overlay and never
    // touches the real caret/selection.
    int lastHighlightBegin_ = -1;
    int lastHighlightEnd_ = -1;
    uint64_t lastCaretBlink_ = 0;

    Modal modal_ = Modal::None;
    std::string modalInput_;
    std::string modalMessage_;
    bool modalSelectAll_ = false;
    int modalListScroll_ = 0;
    int modalPresetIndex_ = -1;  // user preset being renamed / deleted

    struct Line {
        size_t begin = 0, end = 0;
    };
    std::vector<Line> lines_;
    std::vector<double> adv_;
    bool caretVisible_ = true;

    // geometry helpers
    static CRect textRect() { return CRect(26, 123, 434, 470); }
    static CRect knobRect(int i) {
        const double left = 14 + 10 + 83.0 * i;
        return CRect(left, 135, left + 80, 135 + 88);
    }
    static CRect sliderRect(int which) { return which == 0 ? CRect(36, 259, 424, 281) : CRect(36, 325, 424, 347); }
    static CRect toggleRect(int i) {
        const double x = i == 0 ? 36 : (i == 1 ? 138 : 240);
        const double w = i == 0 ? 96 : (i == 1 ? 100 : 196);
        return CRect(x, 384, x + w, 418);
    }
    static CRect toolbarRect(int which);
    static CRect tabRect(int which);
    static CRect loadListRect(int visible) {
        const CRect panel(78, 140, 382, 350);
        return CRect(panel.left + 14, panel.top + 40, panel.right - 14, panel.top + 40 + visible * 20 + 4);
    }
    static CRect loadRowRenRect(const CRect& list, int row) {
        const double top = list.top + 2 + row * 20.0;
        return CRect(list.right - 66, top + 2, list.right - 34, top + 18);
    }
    static CRect loadRowDelRect(const CRect& list, int row) {
        const double top = list.top + 2 + row * 20.0;
        return CRect(list.right - 30, top + 2, list.right - 2, top + 18);
    }

    // model/undo
    bool isModified() const;
    std::string currentPresetName() const;
    void pushTextHistory(int kind);
    void pushSynthHistory();
    void resetSynthHistory();
    void applyOptionsFromUi();
    void applyTextToUi();
    void applyPreset(int index);
    void selectPresetRelative(int delta);

    // text helpers
    void layoutText(CDrawContext* ctx);
    int lineAtY(double y) const;
    size_t byteAtPoint(const CPoint& p) const;
    double xOfByte(size_t pos, size_t* lineOut = nullptr) const;
    void deleteSelection();
    void insertText(const std::string& s);
    void moveCaret(size_t pos, bool extend);
    void moveVertical(int dir, bool extend);
    void textUndoRedo(int dir);
    void synthUndoRedo(int dir);

    // drawing helpers
    void drawBackground(CDrawContext* ctx);
    void drawToolbar(CDrawContext* ctx);
    void drawPresetBar(CDrawContext* ctx);
    void drawTabs(CDrawContext* ctx);
    void drawTextPage(CDrawContext* ctx);
    void drawSynthPage(CDrawContext* ctx);
    void drawPresetMenu(CDrawContext* ctx);
    void drawModal(CDrawContext* ctx);
    void drawKnob(CDrawContext* ctx, int i);
    void drawSlider(CDrawContext* ctx, int which);
    void drawToggle(CDrawContext* ctx, int i);
    void drawToolbarButton(CDrawContext* ctx, const CRect& r, int icon, bool disabled);
    void drawUndoIcon(CDrawContext* ctx, const CRect& r, bool flip, const CColor& c);
    void drawArrowIcon(CDrawContext* ctx, const CRect& r, bool right, const CColor& c);
};

// ============================================================================
EuroFriendEditor::EuroFriendEditor(EuroFriendLem* plugin)
    : VSTGUIEditor(plugin, &kInitialRect), plugin_(plugin) {
    setIdleRate(33);
}

EuroFriendEditor::~EuroFriendEditor() = default;

bool PLUGIN_API EuroFriendEditor::open(void* parent, const PlatformType& platformType) {
    frame = new CFrame(CRect(0, 0, kW, kH), this);
    frame->setBackgroundColor(col(0, 0, 0, 255));
    view_ = new PedalView(CRect(0, 0, kW, kH), plugin_);
    view_->setWantsFocus(true);
    frame->addView(view_);
#if LINUX
    X11::FrameConfig* config = new X11::FrameConfig;
    if (auto lf = getPlatformFactory().asLinuxFactory()) config->runLoop = lf->getRunLoop();
    const bool opened = frame->open(parent, platformType, config);
    delete config;
#else
    const bool opened = frame->open(parent, platformType);
#endif
    if (!opened) {
        frame->forget();
        frame = nullptr;
        view_ = nullptr;
        return false;
    }
    frame->setFocusView(view_);
    view_->syncFromModel(true);
    return true;
}

void PLUGIN_API EuroFriendEditor::close() {
    if (frame) {
        frame->removeAll(true);
        frame->close();
        frame = nullptr;
    }
    view_ = nullptr;
}

CMessageResult EuroFriendEditor::notify(CBaseObject* sender, const char* message) {
    if (message == CVSTGUITimer::kMsgTimer && view_) view_->onTimer();
    return VSTGUIEditor::notify(sender, message);
}

// ============================================================================
PedalView::PedalView(const CRect& size, EuroFriendLem* plugin) : CView(size), plugin_(plugin) {
    setWantsFocus(true);
    fontUi_ = new CFontDesc("Tahoma", 11);
    fontSmall_ = new CFontDesc("Tahoma", 10);
    fontBold_ = new CFontDesc("Tahoma", 10, kBoldFace);
    fontText_ = new CFontDesc("Tahoma", 13);
}

PedalView::~PedalView() {
    if (fontUi_) fontUi_->forget();
    if (fontSmall_) fontSmall_->forget();
    if (fontBold_) fontBold_->forget();
    if (fontText_) fontText_->forget();
}

void PedalView::openSaveModal() {
    modal_ = Modal::Save;
    modalMessage_.clear();
    modalSelectAll_ = false;
    modalInput_ = currentPresetName();
    bool factory = false;
    for (const auto& pr : presets_)
        if (pr.id == presetId_) factory = pr.factory;
    if (factory) {
        // do not offer the system preset name for overwrite
        if (!presets_.empty()) modalInput_ = currentPresetName() + " copy";
    }
    invalid();
}

void PedalView::openRenameModal(int index) {
    if (index < 0 || index >= static_cast<int>(presets_.size())) return;
    if (presets_[static_cast<size_t>(index)].factory) return;
    modal_ = Modal::Rename;
    modalPresetIndex_ = index;
    modalInput_ = presets_[static_cast<size_t>(index)].name;
    modalSelectAll_ = !modalInput_.empty();
    modalMessage_.clear();
    invalid();
}

void PedalView::openDeleteModal(int index) {
    if (index < 0 || index >= static_cast<int>(presets_.size())) return;
    if (presets_[static_cast<size_t>(index)].factory) return;
    modal_ = Modal::ConfirmDelete;
    modalPresetIndex_ = index;
    modalInput_.clear();
    modalSelectAll_ = false;
    modalMessage_.clear();
    invalid();
}

void PedalView::refreshPresetState(bool optionsMayChange) {
    lastRevision_ = plugin_->modelRevision();
    presets_ = plugin_->presetList();
    presetId_ = plugin_->modelPresetId();
    if (optionsMayChange) {
        const vox::LemOptions newOpt = plugin_->modelOptions();
        const bool changed = !sameVisible(newOpt, options_) ||
                             snapshotOptions(newOpt) != snapshotOptions(options_);
        options_ = newOpt;
        if (changed) resetSynthHistory();
    }
    const int n = static_cast<int>(presets_.size());
    modalListScroll_ = std::max(0, std::min(modalListScroll_, std::max(0, n - 7)));
    invalid();
}

void PedalView::commitNameModal() {
    std::string err;
    const bool renaming = modal_ == Modal::Rename;
    const bool ok = renaming ? plugin_->uiRenamePreset(modalPresetIndex_, modalInput_, &err)
                             : plugin_->uiSavePreset(modalInput_, &err);
    if (!ok) {
        modalMessage_ = err.empty() ? (renaming ? "cannot rename preset" : "cannot save preset") : err;
        invalid();
        return;
    }
    refreshPresetState(false);
    modalMessage_.clear();
    modalSelectAll_ = false;
    modalPresetIndex_ = -1;
    modal_ = renaming ? (locked() ? Modal::None : Modal::Load) : Modal::None;
    invalid();
}

void PedalView::commitDeleteModal() {
    std::string err;
    if (!plugin_->uiDeletePreset(modalPresetIndex_, &err)) {
        modalMessage_ = err.empty() ? "cannot delete preset" : err;
        invalid();
        return;
    }
    refreshPresetState(true);
    modalMessage_.clear();
    modalPresetIndex_ = -1;
    modal_ = locked() ? Modal::None : Modal::Load;
    invalid();
}

void PedalView::cancelDragForLock() {
    if (drag_ == Drag::Knob || drag_ == Drag::SliderHit || drag_ == Drag::SliderLead) {
        pushSynthHistory();
        if (activeEditTag_ != 0) plugin_->uiEndEdit(activeEditTag_);
        activeEditTag_ = 0;
    }
    drag_ = Drag::None;
    dragKnob_ = -1;
}

CRect PedalView::toolbarRect(int which) {
    switch (which) {
        case 0: return CRect(18, 14, 46, 38);   // undo
        case 1: return CRect(48, 14, 76, 38);   // redo
        case 2: return CRect(84, 14, 122, 38);  // prev
        case 3: return CRect(124, 14, 162, 38); // next
        case 4: return CRect(318, 14, 365, 38); // load
        case 5: return CRect(367, 14, 414, 38); // save
        default: return CRect(416, 14, 442, 38); // help
    }
}
CRect PedalView::tabRect(int which) {
    return which == 0 ? CRect(16, 78, 90, 102) : CRect(92, 78, 166, 102);
}

void PedalView::syncFromModel(bool force) {
    const uint64_t rev = plugin_->modelRevision();
    if (!force && rev == lastRevision_) return;
    lastRevision_ = rev;
    std::string newText = plugin_->modelText();
    vox::LemOptions newOpt = plugin_->modelOptions();
    std::string newId = plugin_->modelPresetId();
    presets_ = plugin_->presetList();
    presetId_ = newId;
    if (force || newText != text_) {
        text_ = newText;
        textHist_.assign(1, text_);
        textHistIdx_ = 0;
        caret_ = anchor_ = std::min(caret_, text_.size());
    }
    if (force || !sameVisible(newOpt, options_) || snapshotOptions(newOpt) != snapshotOptions(options_)) {
        options_ = newOpt;
        resetSynthHistory();
    }
    lines_.clear();
    adv_.clear();
    invalid();
}

void PedalView::resetSynthHistory() {
    synthHist_.assign(1, snapshotOptions(options_));
    synthHistIdx_ = 0;
}

void PedalView::pushSynthHistory() {
    const std::string s = snapshotOptions(options_);
    if (synthHist_.empty()) {
        synthHist_.push_back(s);
        synthHistIdx_ = 0;
        return;
    }
    if (synthHist_[static_cast<size_t>(synthHistIdx_)] == s) return;
    synthHist_.resize(static_cast<size_t>(synthHistIdx_ + 1));
    synthHist_.push_back(s);
    if (synthHist_.size() > 128) synthHist_.erase(synthHist_.begin());
    synthHistIdx_ = static_cast<int>(synthHist_.size()) - 1;
}

void PedalView::pushTextHistory(int kind) {
    const uint64_t now = nowMs();
    if (!textHist_.empty() && textHistIdx_ >= 0 &&
        textHist_[static_cast<size_t>(textHistIdx_)] == text_) return;
    if (kind != 0 && kind == lastTextEditKind_ && now - lastTextEditMs_ < 700 && !textHist_.empty()) {
        textHist_[static_cast<size_t>(textHistIdx_)] = text_;
    } else {
        textHist_.resize(static_cast<size_t>(textHistIdx_ + 1));
        textHist_.push_back(text_);
        if (textHist_.size() > 512) textHist_.erase(textHist_.begin());
        textHistIdx_ = static_cast<int>(textHist_.size()) - 1;
    }
    lastTextEditKind_ = kind;
    lastTextEditMs_ = now;
}

bool PedalView::isModified() const {
    for (const auto& p : presets_) {
        if (p.id == presetId_) return !sameVisible(options_, p.options);
    }
    return false;
}

std::string PedalView::currentPresetName() const {
    for (const auto& p : presets_)
        if (p.id == presetId_) return p.name;
    const size_t pos = presetId_.find(':');
    if (pos != std::string::npos && pos + 1 < presetId_.size()) return presetId_.substr(pos + 1);
    return presetId_.empty() ? "default" : presetId_;
}

void PedalView::applyOptionsFromUi() {
    plugin_->uiSetOptions(options_);
    lastRevision_ = plugin_->modelRevision();
    invalid();
}

void PedalView::applyTextToUi() {
    plugin_->uiSetText(text_);
    lastRevision_ = plugin_->modelRevision();
    lastHighlightBegin_ = -1;
    lastHighlightEnd_ = -1;
    invalid();
}

void PedalView::applyPreset(int index) {
    const int n = static_cast<int>(presets_.size());
    if (n == 0) return;
    index = ((index % n) + n) % n;
    plugin_->uiApplyPreset(index, true);
    lastRevision_ = plugin_->modelRevision();
    options_ = plugin_->modelOptions();
    presetId_ = plugin_->modelPresetId();
    presets_ = plugin_->presetList();
    resetSynthHistory();
    presetMenuOpen_ = false;
    invalid();
}

void PedalView::selectPresetRelative(int delta) {
    const int n = static_cast<int>(presets_.size());
    if (n == 0) return;
    int cur = 0;
    for (int i = 0; i < n; ++i)
        if (presets_[static_cast<size_t>(i)].id == presetId_) cur = i;
    applyPreset(cur + delta);
}

void PedalView::onTimer() {
    syncFromModel(false);
    const bool isLocked = locked();
    if (isLocked) {
        bool changed = wasLocked_ != isLocked;
        if (presetMenuOpen_) { presetMenuOpen_ = false; changed = true; }
        // Load / rename / delete change the synth, so they close when playback
        // starts. Save and Help do not touch the synth and stay usable.
        if (modal_ == Modal::Load || modal_ == Modal::Rename || modal_ == Modal::ConfirmDelete) {
            modal_ = Modal::None;
            modalPresetIndex_ = -1;
            modalMessage_.clear();
            changed = true;
        }
        if (drag_ != Drag::None) { cancelDragForLock(); changed = true; }
        if (textFocused_) { textFocused_ = false; changed = true; }
        if (changed) invalid();
    } else if (wasLocked_) {
        invalid();
    }
    wasLocked_ = isLocked;
    const uint64_t now = nowMs();
    int b = -1, e = -1;
    const bool has = plugin_->currentWord(b, e);
    int nb = -1, ne = -1;
    if (activeTab_ == 0 && !text_.empty() && has && b >= 0 && e >= b &&
        static_cast<size_t>(e) <= text_.size()) {
        nb = b;
        ne = e;
    }
    if (nb != lastHighlightBegin_ || ne != lastHighlightEnd_) {
        lastHighlightBegin_ = nb;
        lastHighlightEnd_ = ne;
        invalidRect(textRect());
    }
    if (textFocused_ && activeTab_ == 0 && now - lastCaretBlink_ > 450) {
        lastCaretBlink_ = now;
        caretVisible_ = !caretVisible_;
        invalidRect(CRect(26, 123, 434, 470));
    }
}

// ---------------- text layout ----------------
void PedalView::layoutText(CDrawContext* ctx) {
    ctx->setFont(fontText_, 13);
    adv_.assign(text_.size(), 0.0);
    lines_.clear();
    const double maxW = textRect().getWidth() - 14.0;
    size_t lineStart = 0;
    double x = 0.0;
    size_t i = 0;
    while (i < text_.size()) {
        if (text_[i] == '\n') {
            lines_.push_back(Line{lineStart, i});
            ++i;
            lineStart = i;
            x = 0.0;
            continue;
        }
        size_t len = utf8Len(static_cast<unsigned char>(text_[i]));
        if (i + len > text_.size()) len = 1;
        std::string ch = text_.substr(i, len);
        const double w = ctx->getStringWidth(ch.c_str());
        if (x + w > maxW && i > lineStart) {
            lines_.push_back(Line{lineStart, i});
            lineStart = i;
            x = 0.0;
        }
        adv_[i] = w;
        x += w;
        i += len;
    }
    lines_.push_back(Line{lineStart, text_.size()});
}

int PedalView::lineAtY(double y) const {
    if (lines_.empty()) return 0;
    int idx = static_cast<int>((y - (textRect().top + 5.0)) / 18.0);
    if (idx < 0) idx = 0;
    if (idx >= static_cast<int>(lines_.size())) idx = static_cast<int>(lines_.size()) - 1;
    return idx;
}

size_t PedalView::byteAtPoint(const CPoint& p) const {
    if (lines_.empty()) return 0;
    int li = lineAtY(p.y);
    const Line& ln = lines_[static_cast<size_t>(li)];
    const double x0 = p.x - (textRect().left + 7.0);
    double x = 0.0;
    size_t i = ln.begin;
    while (i < ln.end) {
        size_t len = utf8Len(static_cast<unsigned char>(text_[i]));
        if (i + len > ln.end) len = 1;
        const double w = adv_.empty() ? 0.0 : adv_[i];
        if (x0 < x + w * 0.5) return i;
        x += w;
        i += len;
    }
    return ln.end;
}

double PedalView::xOfByte(size_t pos, size_t* lineOut) const {
    if (lines_.empty()) {
        if (lineOut) *lineOut = 0;
        return 0.0;
    }
    size_t li = 0;
    for (size_t k = 0; k < lines_.size(); ++k) {
        if (pos >= lines_[k].begin && pos <= lines_[k].end) { li = k; break; }
        if (pos > lines_[k].end) li = k;
    }
    if (lineOut) *lineOut = li;
    const Line& ln = lines_[li];
    const size_t endPos = std::min(pos, ln.end);
    double x = 0.0;
    size_t i = ln.begin;
    while (i < endPos) {
        size_t len = utf8Len(static_cast<unsigned char>(text_[i]));
        if (i + len > endPos) len = 1;
        x += adv_.empty() ? 0.0 : adv_[i];
        i += len;
    }
    return x;
}

void PedalView::deleteSelection() {
    if (anchor_ == caret_) return;
    size_t a = std::min(anchor_, caret_), b = std::max(anchor_, caret_);
    a = std::min(a, text_.size());
    b = std::min(b, text_.size());
    text_.erase(a, b - a);
    caret_ = anchor_ = a;
    lines_.clear();
}

void PedalView::insertText(const std::string& s) {
    deleteSelection();
    const size_t pos = std::min(caret_, text_.size());
    text_.insert(pos, s);
    caret_ = anchor_ = pos + s.size();
    lines_.clear();
}

void PedalView::moveCaret(size_t pos, bool extend) {
    pos = std::min(pos, text_.size());
    if (!extend) anchor_ = pos;
    caret_ = pos;
    caretVisible_ = true;
    lastCaretBlink_ = nowMs();
    invalidRect(CRect(26, 123, 434, 470));
}

void PedalView::moveVertical(int dir, bool extend) {
    if (lines_.empty()) return;
    size_t li = 0;
    xOfByte(caret_, &li);
    const double x = xOfByte(caret_);
    int target = static_cast<int>(li) + dir;
    if (target < 0) target = 0;
    if (target >= static_cast<int>(lines_.size())) target = static_cast<int>(lines_.size()) - 1;
    const Line& ln = lines_[static_cast<size_t>(target)];
    double cur = 0.0;
    size_t i = ln.begin;
    size_t best = ln.begin;
    while (i < ln.end) {
        size_t len = utf8Len(static_cast<unsigned char>(text_[i]));
        if (i + len > ln.end) len = 1;
        const double w = adv_.empty() ? 0.0 : adv_[i];
        if (cur + w * 0.5 > x) break;
        cur += w;
        best = i + len;
        i += len;
    }
    moveCaret(best, extend);
}

void PedalView::textUndoRedo(int dir) {
    if (textHist_.empty()) return;
    int ni = textHistIdx_ + dir;
    if (ni < 0 || ni >= static_cast<int>(textHist_.size())) return;
    textHistIdx_ = ni;
    text_ = textHist_[static_cast<size_t>(ni)];
    caret_ = anchor_ = text_.size();
    lines_.clear();
    lastTextEditKind_ = 0;
    applyTextToUi();
}

void PedalView::synthUndoRedo(int dir) {
    if (synthHist_.empty()) return;
    int ni = synthHistIdx_ + dir;
    if (ni < 0 || ni >= static_cast<int>(synthHist_.size())) return;
    synthHistIdx_ = ni;
    vox::LemSessionState st;
    if (!vox::deserializeLemSessionState(synthHist_[static_cast<size_t>(ni)], st, nullptr)) return;
    options_ = st.options;
    applyOptionsFromUi();
}

// ---------------- drawing ----------------
void PedalView::draw(CDrawContext* ctx) {
    ctx->setDrawMode(kAntiAliasing);
    drawBackground(ctx);
    drawToolbar(ctx);
    drawPresetBar(ctx);
    drawTabs(ctx);
    if (activeTab_ == 0) drawTextPage(ctx);
    else drawSynthPage(ctx);
    if (locked()) {
        // Visual cue that editing controls are locked while playback runs;
        // tabs, Save and Help stay active (tabs/help sit outside this overlay
        // and Save/Help are drawn undimmed).
        ctx->setFillColor(col(8, 22, 43, 105));
        ctx->drawRect(CRect(14, 43, 446, 68), kDrawFilled);
        ctx->drawRect(CRect(10, 107, 450, 480), kDrawFilled);
    }
    if (presetMenuOpen_) drawPresetMenu(ctx);
    if (modal_ != Modal::None) drawModal(ctx);
}

void PedalView::drawBackground(CDrawContext* ctx) {
    // flat blue pedal body with a subtle top-to-bottom shade
    CGraphicsPath* body = ctx->createGraphicsPath();
    if (body) {
        body->addRect(CRect(0, 0, kW, kH));
        CGradient* g = CGradient::create(0.0, 1.0, col(49, 99, 166), col(43, 89, 151));
        if (g) {
            ctx->fillLinearGradient(body, *g, CPoint(0, 0), CPoint(0, kH));
            g->forget();
        }
        body->forget();
    }
    // subtle horizontal wear bands to emulate the printed/textured pedal face
    ctx->setFrameColor(col(20, 50, 92, 26));
    ctx->setLineWidth(1);
    for (int y = 112; y < 460; y += 7) ctx->drawLine(LinePair(CPoint(8, y + 0.5), CPoint(kW - 8, y + 0.5)));
    // inset frame
    strokeRound(ctx, CRect(5, 5, kW - 5, kH - 5), 3, col(7, 22, 43, 140), 1);
    // screws
    const CPoint screws[4] = {CPoint(12, 12), CPoint(448, 12), CPoint(12, 488), CPoint(448, 488)};
    for (const auto& s : screws) {
        fillCircleRadial(ctx, s, 4.2, col(171, 192, 220), col(23, 48, 79), CPoint(-1.5, -1.5));
        strokeRound(ctx, CRect(s.x - 4, s.y - 4, s.x + 4, s.y + 4), 4, col(7, 22, 43, 200), 1);
        ctx->setFrameColor(col(18, 40, 70, 220));
        ctx->setLineWidth(1);
        ctx->drawLine(LinePair(CPoint(s.x - 2.5, s.y + 1.5), CPoint(s.x + 2.5, s.y - 1.5)));
    }
    // racing corner stripes, top-right
    {
        PointList p1 = {CPoint(460, 69), CPoint(460, 80), CPoint(392, 100), CPoint(374, 100)};
        ctx->setFillColor(col(28, 64, 112, 190));
        ctx->drawPolygon(p1, kDrawFilled);
        PointList p2 = {CPoint(460, 85), CPoint(460, 91), CPoint(412, 101), CPoint(402, 101)};
        ctx->setFillColor(col(28, 64, 112, 135));
        ctx->drawPolygon(p2, kDrawFilled);
    }
    // checker band along bottom
    {
        const double x0 = 14, y0 = 464;
        for (int row = 0; row < 3; ++row) {
            for (int cx = 0; cx < 36; ++cx) {
                if (((cx + row) & 1) == 0) {
                    const double x = x0 + cx * 12.0;
                    ctx->setFillColor(col(28, 64, 112, 155));
                    ctx->drawRect(CRect(x, y0 + row * 6.0, x + 12.0, y0 + row * 6.0 + 6.0), kDrawFilled);
                }
            }
        }
    }
}

void PedalView::drawUndoIcon(CDrawContext* ctx, const CRect& r, bool flip, const CColor& c) {
    const double cx = r.getCenter().x, cy = r.getCenter().y;
    auto X = [&](double x) { return flip ? cx - x : cx + x; };
    std::vector<CPoint> pts = {
        CPoint(X(-4.2), cy - 4.2), CPoint(X(-8.2), cy - 0.2), CPoint(X(-4.2), cy + 3.8)
    };
    drawPolyline(ctx, pts, c, 1.7);
    // curved hook made of short segments
    std::vector<CPoint> hook;
    hook.push_back(CPoint(X(-8.2), cy - 0.2));
    hook.push_back(CPoint(X(0), cy - 0.2));
    hook.push_back(CPoint(X(4), cy + 0.4));
    hook.push_back(CPoint(X(6.2), cy + 2.6));
    hook.push_back(CPoint(X(6.2), cy + 5.2));
    hook.push_back(CPoint(X(4.2), cy + 6.4));
    drawPolyline(ctx, hook, c, 1.7);
}

void PedalView::drawArrowIcon(CDrawContext* ctx, const CRect& r, bool right, const CColor& c) {
    const double cx = r.getCenter().x, cy = r.getCenter().y;
    const double s = right ? 1.0 : -1.0;
    drawPolyline(ctx, {CPoint(cx - 5.2 * s, cy), CPoint(cx + 5.2 * s, cy)}, c, 1.7);
    drawPolyline(ctx, {CPoint(cx + 1.2 * s, cy - 4), CPoint(cx + 5.4 * s, cy), CPoint(cx + 1.2 * s, cy + 4)}, c, 1.7);
}

void PedalView::drawToolbarButton(CDrawContext* ctx, const CRect& r, int icon, bool disabled) {
    fillRoundGradient(ctx, r, 2, dim(col(40, 83, 138), disabled ? 0.45 : 1.0),
                      dim(col(25, 56, 95), disabled ? 0.45 : 1.0), true);
    strokeRound(ctx, r, 2, dim(col(10, 27, 51), disabled ? 0.5 : 1.0), 1);
    ctx->setFrameColor(dim(col(255, 255, 255, 46), disabled ? 0.4 : 1.0));
    ctx->setLineWidth(1);
    ctx->drawLine(LinePair(CPoint(r.left + 2, r.top + 1.5), CPoint(r.right - 2, r.top + 1.5)));
    const CColor ink = dim(col(220, 233, 251), disabled ? 0.36 : 1.0);
    if (icon == 0) drawUndoIcon(ctx, r, false, ink);
    else if (icon == 1) drawUndoIcon(ctx, r, true, ink);
    else if (icon == 2) drawArrowIcon(ctx, r, false, ink);
    else if (icon == 3) drawArrowIcon(ctx, r, true, ink);
    else if (icon >= 4) {
        ctx->setFont(fontUi_, 11);
        ctx->setFontColor(ink);
        const char* txt = icon == 4 ? "load" : (icon == 5 ? "save" : "?");
        ctx->drawString(txt, r, kCenterText);
    }
}

void PedalView::drawToolbar(CDrawContext* ctx) {
    const bool textMode = activeTab_ == 0;
    const bool isLocked = locked();
    const bool canUndo = textMode ? (textHistIdx_ > 0) : (synthHistIdx_ > 0);
    const bool canRedo = textMode ? (textHistIdx_ + 1 < static_cast<int>(textHist_.size()))
                                  : (synthHistIdx_ + 1 < static_cast<int>(synthHist_.size()));
    drawToolbarButton(ctx, toolbarRect(0), 0, !canUndo || isLocked);
    drawToolbarButton(ctx, toolbarRect(1), 1, !canRedo || isLocked);
    drawToolbarButton(ctx, toolbarRect(2), 2, presets_.empty() || isLocked);
    drawToolbarButton(ctx, toolbarRect(3), 3, presets_.empty() || isLocked);
    drawToolbarButton(ctx, toolbarRect(4), 4, isLocked);
    drawToolbarButton(ctx, toolbarRect(5), 5, false);  // Save stays available
    drawToolbarButton(ctx, toolbarRect(6), 6, false);  // Help stays available
}

void PedalView::drawPresetBar(CDrawContext* ctx) {
    const CRect r(16, 44, 444, 68);
    fillRound(ctx, r, 2, col(15, 37, 67));
    strokeRound(ctx, r, 2, col(8, 26, 49), 1);
    // recessed top shadow
    ctx->setFrameColor(col(0, 0, 0, 95));
    ctx->setLineWidth(2);
    ctx->drawLine(LinePair(CPoint(r.left + 2, r.top + 2.5), CPoint(r.right - 2, r.top + 2.5)));
    const std::string name = currentPresetName();
    const bool mod = isModified();
    ctx->setFont(fontUi_, 12);
    const std::string star = "*";
    const double wName = ctx->getStringWidth(name.c_str());
    const double wStar = mod ? ctx->getStringWidth(star.c_str()) : 0.0;
    const double total = wName + (mod ? wStar + 5.0 : 0.0);
    double x = r.getCenter().x - total * 0.5;
    if (mod) {
        ctx->setFontColor(col(255, 229, 160));
        ctx->drawString(star.c_str(), CRect(x, r.top + 2, x + wStar + 2, r.bottom - 1), kLeftText);
        x += wStar + 5.0;
    }
    ctx->setFontColor(col(219, 233, 255));
    ctx->drawString(name.c_str(), CRect(x, r.top + 2, r.right - 18, r.bottom - 1), kLeftText);
    // caret
    PointList tri = {CPoint(r.right - 14, r.top + 9), CPoint(r.right - 6, r.top + 9), CPoint(r.right - 10, r.top + 14)};
    ctx->setFillColor(col(143, 170, 208));
    ctx->drawPolygon(tri, kDrawFilled);
}

void PedalView::drawTabs(CDrawContext* ctx) {
    for (int i = 0; i < 2; ++i) {
        const CRect r = tabRect(i);
        const bool active = activeTab_ == i;
        if (active) {
            fillRoundGradient(ctx, r, 2, col(55, 109, 175), col(55, 109, 175), true);
            ctx->setFrameColor(col(255, 255, 255, 60));
            ctx->setLineWidth(1);
            ctx->drawLine(LinePair(CPoint(r.left + 2, r.top + 1.5), CPoint(r.right - 2, r.top + 1.5)));
        } else {
            fillRoundGradient(ctx, r, 2, col(35, 75, 125), col(35, 75, 125), true);
        }
        ctx->setFrameColor(col(13, 35, 64));
        ctx->setLineWidth(1);
        ctx->drawLine(LinePair(CPoint(r.left, r.bottom), CPoint(r.right, r.bottom)));
        strokeRound(ctx, r, 2, col(13, 35, 64), 1);
        ctx->setFont(fontUi_, 11);
        ctx->setFontColor(active ? col(255, 255, 255) : col(185, 208, 238));
        ctx->drawString(i == 0 ? "text" : "synth", r, kCenterText);
    }
}

void PedalView::drawTextPage(CDrawContext* ctx) {
    const CRect r = textRect();
    ctx->setFillColor(col(255, 255, 255));
    ctx->drawRect(r, kDrawFilled);
    // inner shadow / border
    ctx->setFrameColor(col(111, 142, 175));
    ctx->setLineWidth(1);
    ctx->drawLine(LinePair(CPoint(r.left, r.top), CPoint(r.right, r.top)));
    ctx->drawLine(LinePair(CPoint(r.left, r.top), CPoint(r.left, r.bottom)));
    ctx->setFrameColor(col(62, 94, 131));
    ctx->drawLine(LinePair(CPoint(r.right, r.top), CPoint(r.right, r.bottom)));
    ctx->drawLine(LinePair(CPoint(r.left, r.bottom), CPoint(r.right, r.bottom)));
    ctx->setFrameColor(col(0, 0, 0, 55));
    ctx->setLineWidth(1);
    ctx->drawLine(LinePair(CPoint(r.left + 1, r.top + 1), CPoint(r.right - 1, r.top + 1)));
    ctx->drawLine(LinePair(CPoint(r.left + 1, r.top + 1), CPoint(r.left + 1, r.bottom - 1)));

    ctx->setClipRect(r);
    layoutText(ctx);
    const double x0 = r.left + 7.0;
    const double y0 = r.top + 5.0;
    const size_t selA = std::min(anchor_, caret_), selB = std::max(anchor_, caret_);
    const bool hasSel = selA != selB;
    const size_t playA = lastHighlightBegin_ >= 0
        ? std::min(static_cast<size_t>(lastHighlightBegin_), text_.size()) : 0;
    const size_t playB = lastHighlightEnd_ > lastHighlightBegin_ && lastHighlightEnd_ >= 0
        ? std::min(static_cast<size_t>(lastHighlightEnd_), text_.size()) : 0;
    const bool hasPlay = playB > playA;
    for (size_t li = 0; li < lines_.size(); ++li) {
        const Line& ln = lines_[li];
        const double y = y0 + static_cast<double>(li) * 18.0;
        if (hasPlay && playB > ln.begin && playA < ln.end) {
            const size_t a = std::max(playA, ln.begin), b = std::min(playB, ln.end);
            const double xa = xOfByte(a), xb = xOfByte(b);
            ctx->setFillColor(col(255, 228, 145));
            ctx->drawRect(CRect(x0 + xa - 1.0, y - 1.0, x0 + xb + 1.0, y + 17.0), kDrawFilled);
        }
        if (hasSel && selB > ln.begin && selA < ln.end) {
            const size_t a = std::max(selA, ln.begin), b = std::min(selB, ln.end);
            const double xa = xOfByte(a), xb = xOfByte(b);
            ctx->setFillColor(col(44, 112, 214));
            ctx->drawRect(CRect(x0 + xa, y - 1.0, x0 + xb, y + 17.0), kDrawFilled);
        }
        ctx->setFont(fontText_, 13);
        if (!hasSel || selB <= ln.begin || selA >= ln.end) {
            ctx->setFontColor(col(17, 17, 17));
            if (ln.end > ln.begin) {
                const std::string s = text_.substr(ln.begin, ln.end - ln.begin);
                ctx->drawString(s.c_str(), CRect(x0, y, x0 + 380, y + 18), kLeftText);
            }
            continue;
        }
        const size_t a = std::max(selA, ln.begin), b = std::min(selB, ln.end);
        auto drawPart = [&](size_t s, size_t e, const CColor& c) {
            if (e <= s) return;
            const double xs = xOfByte(s);
            const std::string str = text_.substr(s, e - s);
            ctx->setFontColor(c);
            ctx->drawString(str.c_str(), CRect(x0 + xs, y, x0 + 380, y + 18), kLeftText);
        };
        drawPart(ln.begin, a, col(17, 17, 17));
        drawPart(a, b, col(255, 255, 255));
        drawPart(b, ln.end, col(17, 17, 17));
    }
    if (textFocused_ && caretVisible_) {
        size_t li = 0;
        const double x = xOfByte(caret_, &li);
        const double y = y0 + static_cast<double>(li) * 18.0;
        ctx->setFrameColor(col(17, 17, 17));
        ctx->setLineWidth(1);
        ctx->drawLine(LinePair(CPoint(x0 + x, y), CPoint(x0 + x, y + 16)));
    }
    ctx->resetClipRect();
}

void PedalView::drawKnob(CDrawContext* ctx, int i) {
    static const char* names[5] = {"accent", "glide", "vibrato", "depth", "micro"};
    struct Cfg { double min, max; int dec; const char* unit; double value; } cfg[5] = {
        {0, 100, 0, "%", options_.accent * 100.0},
        {0, 120, 0, " ms", options_.glideMs},
        {3, 8, 1, " hz", options_.vibratoRateHz},
        {0, 60, 0, " ct", options_.vibratoDepthCents},
        {0, 8, 1, " ct", options_.microCents},
    };
    const CRect kr = knobRect(i);
    const CPoint c(kr.left + 40, kr.top + 32);
    // shadow, rim, face
    ctx->setFillColor(col(4, 14, 28, 100));
    CGraphicsPath* sh = ctx->createGraphicsPath();
    if (sh) {
        sh->addEllipse(CRect(c.x - 26, c.y - 24, c.x + 26, c.y + 28));
        fillPath(ctx, sh, col(4, 14, 28, 100));
        sh->forget();
    }
    fillCircleLinear(ctx, c, 25, col(184, 203, 227), col(22, 46, 79));
    strokeRound(ctx, CRect(c.x - 25, c.y - 25, c.x + 25, c.y + 25), 25, col(7, 22, 43), 1.3);
    fillCircleRadial(ctx, c, 19, col(72, 110, 159), col(15, 35, 64), CPoint(-6, -7));
    strokeRound(ctx, CRect(c.x - 19, c.y - 19, c.x + 19, c.y + 19), 19, col(10, 27, 51), 1);
    const double norm = std::max(0.0, std::min(1.0, (cfg[i].value - cfg[i].min) / (cfg[i].max - cfg[i].min)));
    const double ang = (-120.0 + 240.0 * norm) * 3.14159265358979323846 / 180.0;
    // pointer: starts near top (0,-19) and ends (0,-6), rotated clockwise
    auto rot = [&](double x, double y) {
        return CPoint(c.x + x * std::cos(ang) - y * std::sin(ang), c.y + x * std::sin(ang) + y * std::cos(ang));
    };
    drawPolyline(ctx, {rot(0, -18.5), rot(0, -6.5)}, col(244, 248, 255), 3);
    fillCircleLinear(ctx, c, 3.2, col(201, 215, 232), col(120, 145, 178));
    strokeRound(ctx, CRect(c.x - 3.2, c.y - 3.2, c.x + 3.2, c.y + 3.2), 3.2, col(10, 27, 51), 0.8);
    // name and value
    ctx->setFont(fontUi_, 11);
    ctx->setFontColor(col(215, 230, 251));
    ctx->drawString(names[i], CRect(kr.left, kr.top + 65, kr.right, kr.top + 81), kCenterText);
    char val[32];
    std::snprintf(val, sizeof(val), "%.*f%s", cfg[i].dec, cfg[i].value, cfg[i].unit);
    ctx->setFont(fontSmall_, 10);
    ctx->setFontColor(col(255, 231, 163));
    ctx->drawString(val, CRect(kr.left, kr.top + 78, kr.right, kr.top + 93), kCenterText);
}

void PedalView::drawSlider(CDrawContext* ctx, int which) {
    const CRect r = sliderRect(which);
    const double minV = which == 0 ? -50.0 : 20.0;
    const double maxV = which == 0 ? 50.0 : 90.0;
    const double val = which == 0 ? options_.hitOffsetMs : options_.consonantLeadMs;
    const double norm = std::max(0.0, std::min(1.0, (val - minV) / (maxV - minV)));
    ctx->setFont(fontUi_, 11);
    ctx->setFontColor(col(215, 230, 251));
    const char* label = which == 0 ? "vocal hit" : "consonant lead";
    ctx->drawString(label, CRect(36, r.top - 20, 250, r.top - 3), kLeftText);
    ctx->setFontColor(col(255, 231, 163));
    const std::string vs = which == 0 ? fmtHit(options_.hitOffsetMs)
                                      : (std::to_string(static_cast<int>(std::llround(options_.consonantLeadMs))) + " ms");
    ctx->drawString(vs.c_str(), CRect(336, r.top - 20, 424, r.top - 3), kRightText);
    // track
    const CRect track(44, r.top + 7, 416, r.top + 17);
    fillRound(ctx, CRect(track.left, track.top, track.right, track.bottom), 1, col(18, 44, 78));
    strokeRound(ctx, CRect(track.left, track.top, track.right, track.bottom), 1, col(8, 26, 49), 1);
    ctx->setFrameColor(col(0, 0, 0, 120));
    ctx->setLineWidth(2);
    ctx->drawLine(LinePair(CPoint(track.left + 2, track.top + 2.5), CPoint(track.right - 2, track.top + 2.5)));
    if (which == 0) {
        ctx->setFrameColor(col(169, 194, 226, 170));
        ctx->setLineWidth(1);
        ctx->drawLine(LinePair(CPoint(230, r.top + 1), CPoint(230, r.top + 19)));
    }
    const double tx = track.left + 8.0 + norm * (track.getWidth() - 16.0);
    // shadow
    ctx->setFillColor(col(0, 0, 0, 95));
    ctx->drawRect(CRect(tx - 8, r.top + 3, tx + 8, r.top + 25), kDrawFilled);
    const CRect thumb(tx - 8, r.top + 1, tx + 8, r.top + 23);
    CGraphicsPath* p = ctx->createGraphicsPath();
    if (p) {
        p->addRect(thumb);
        const CColor stops[4] = {col(127, 153, 185), col(238, 243, 250), col(203, 217, 234), col(112, 139, 171)};
        CGradient* g = CGradient::create({{0.0, stops[0]}, {0.42, stops[1]}, {0.56, stops[2]}, {1.0, stops[3]}});
        if (g) {
            ctx->fillLinearGradient(p, *g, CPoint(thumb.left, thumb.top), CPoint(thumb.right, thumb.top));
            g->forget();
        }
        p->forget();
    }
    strokeRound(ctx, thumb, 1, col(8, 26, 49), 1);
    ctx->setFrameColor(col(255, 255, 255, 170));
    ctx->setLineWidth(1);
    ctx->drawLine(LinePair(CPoint(thumb.left + 2, thumb.top + 2), CPoint(thumb.right - 2, thumb.top + 2)));
}

void PedalView::drawToggle(CDrawContext* ctx, int i) {
    static const char* labels[3] = {"eq", "perf", "protect consonants"};
    const bool on = i == 0 ? options_.eq : (i == 1 ? options_.perf : options_.protectConsonants);
    const CRect r = toggleRect(i);
    const CPoint c(r.left + 16, r.top + 17);
    // shadow
    CGraphicsPath* sh = ctx->createGraphicsPath();
    if (sh) {
        sh->addEllipse(CRect(c.x - 11, c.y - 9, c.x + 11, c.y + 13));
        fillPath(ctx, sh, col(4, 14, 28, 95));
        sh->forget();
    }
    fillCircleLinear(ctx, c, 12, col(56, 88, 130), col(12, 32, 59));
    strokeRound(ctx, CRect(c.x - 12, c.y - 12, c.x + 12, c.y + 12), 12, col(7, 22, 43), 1);
    fillCircleRadial(ctx, c, 9.5, col(169, 191, 220), col(26, 52, 86), CPoint(-3, -3));
    strokeRound(ctx, CRect(c.x - 9.5, c.y - 9.5, c.x + 9.5, c.y + 9.5), 9.5, col(7, 22, 43), 1);
    fillRound(ctx, CRect(c.x - 4.6, c.y - 4.6, c.x + 4.6, c.y + 4.6), 4.6, col(13, 33, 60));
    const double theta = (on ? -32.0 : 148.0) * 3.14159265358979323846 / 180.0;
    const CPoint tip(c.x + std::sin(theta) * 12.0, c.y - std::cos(theta) * 12.0);
    ctx->setFrameColor(col(10, 27, 51));
    ctx->setLineWidth(6);
    ctx->drawLine(LinePair(c, tip));
    ctx->setFrameColor(col(230, 240, 252));
    ctx->setLineWidth(4);
    ctx->drawLine(LinePair(c, tip));
    ctx->setFrameColor(col(255, 255, 255, 150));
    ctx->setLineWidth(1);
    ctx->drawLine(LinePair(CPoint(c.x - 1, c.y - 2), CPoint(tip.x - 1, tip.y - 2)));
    // label and explicit state
    ctx->setFont(fontUi_, 11);
    ctx->setFontColor(col(215, 230, 251));
    const double lw = ctx->getStringWidth(labels[i]);
    ctx->drawString(labels[i], CRect(r.left + 38, r.top + 8, r.right, r.top + 27), kLeftText);
    ctx->setFont(fontBold_, 10);
    ctx->setFontColor(on ? col(255, 231, 163) : col(159, 182, 212));
    ctx->drawString(on ? "on" : "off", CRect(r.left + 38 + lw + 6, r.top + 9, r.right, r.top + 27), kLeftText);
}

void PedalView::drawSynthPage(CDrawContext* ctx) {
    for (int i = 0; i < 5; ++i) drawKnob(ctx, i);
    drawSlider(ctx, 0);
    drawSlider(ctx, 1);
    for (int i = 0; i < 3; ++i) drawToggle(ctx, i);
}

void PedalView::drawPresetMenu(CDrawContext* ctx) {
    const int n = static_cast<int>(presets_.size());
    const int rowH = 20;
    const int maxRows = 14;
    const int visible = std::min(n, maxRows);
    if (visible <= 0) return;
    presetMenuScroll_ = std::max(0, std::min(presetMenuScroll_, std::max(0, n - maxRows)));
    const CRect r(16, 68, 444, 68 + 6 + visible * rowH);
    ctx->setFillColor(col(0, 0, 0, 90));
    ctx->drawRect(CRect(r.left + 3, r.top + 4, r.right + 3, r.bottom + 4), kDrawFilled);
    fillRound(ctx, r, 2, col(17, 42, 75));
    strokeRound(ctx, r, 2, col(8, 26, 49), 1);
    ctx->setFont(fontUi_, 11);
    for (int row = 0; row < visible; ++row) {
        const int idx = presetMenuScroll_ + row;
        if (idx < 0 || idx >= n) continue;
        const Preset& p = presets_[static_cast<size_t>(idx)];
        const CRect rr(r.left + 1, r.top + 3 + row * rowH, r.right - 1, r.top + 3 + (row + 1) * rowH);
        if (p.id == presetId_) {
            ctx->setFillColor(col(30, 65, 111));
            ctx->drawRect(rr, kDrawFilled);
        } else if (idx == hoveredPreset_) {
            ctx->setFillColor(col(39, 81, 138));
            ctx->drawRect(rr, kDrawFilled);
        }
        ctx->setFontColor((p.id == presetId_ || idx == hoveredPreset_) ? col(255, 255, 255) : col(207, 224, 248));
        ctx->drawString(p.name.c_str(), CRect(rr.left + 9, rr.top, rr.right - 9, rr.bottom), kLeftText);
    }
    if (n > maxRows) {
        ctx->setFont(fontSmall_, 10);
        ctx->setFontColor(col(160, 184, 216));
        ctx->drawString("scroll for more", CRect(r.left, r.bottom - 2, r.right, r.bottom + 12), kCenterText);
    }
}

namespace {
std::string fitUiText(CDrawContext* ctx, const std::string& text, double maxWidth) {
    if (ctx->getStringWidth(text.c_str()) <= maxWidth) return text;
    std::string s = text;
    const std::string dots = "...";
    while (!s.empty() && ctx->getStringWidth((s + dots).c_str()) > maxWidth)
        s.erase(prevChar(s, s.size()));
    return s + dots;
}

std::vector<std::string> wrapUiText(CDrawContext* ctx, const std::string& text, double maxWidth) {
    std::vector<std::string> out;
    std::string line;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t sp = text.find(' ', pos);
        const std::string word = text.substr(pos, sp == std::string::npos ? std::string::npos : sp - pos);
        const std::string cand = line.empty() ? word : line + " " + word;
        if (!line.empty() && ctx->getStringWidth(cand.c_str()) > maxWidth) {
            out.push_back(line);
            line = word;
        } else {
            line = cand;
        }
        if (sp == std::string::npos) break;
        pos = sp + 1;
    }
    if (!line.empty() || out.empty()) out.push_back(line);
    return out;
}
}  // namespace

void PedalView::drawModal(CDrawContext* ctx) {
    ctx->setFillColor(col(0, 0, 0, 110));
    ctx->drawRect(CRect(0, 0, kW, kH), kDrawFilled);
    const CRect panel = modal_ == Modal::Help ? CRect(50, 70, 410, 430) : CRect(78, 140, 382, 350);
    ctx->setFillColor(col(0, 0, 0, 100));
    ctx->drawRect(CRect(panel.left + 4, panel.top + 5, panel.right + 4, panel.bottom + 5), kDrawFilled);
    fillRound(ctx, panel, 3, col(28, 60, 103));
    strokeRound(ctx, panel, 3, col(8, 26, 49), 1);
    ctx->setFont(fontUi_, 12);
    ctx->setFontColor(col(233, 242, 255));
    if (modal_ == Modal::Save || modal_ == Modal::Rename) {
        const bool renaming = modal_ == Modal::Rename;
        ctx->drawString(renaming ? "rename preset" : "save preset",
                        CRect(panel.left + 14, panel.top + 10, panel.right - 14, panel.top + 32), kLeftText);
        ctx->setFont(fontUi_, 11);
        ctx->setFontColor(col(190, 210, 238));
        ctx->drawString("name", CRect(panel.left + 14, panel.top + 44, panel.right - 14, panel.top + 62), kLeftText);
        const CRect ir(panel.left + 14, panel.top + 64, panel.right - 14, panel.top + 86);
        ctx->setFillColor(col(15, 35, 63));
        ctx->drawRect(ir, kDrawFilled);
        strokeRound(ctx, ir, 1, col(8, 26, 49), 1);
        ctx->setFont(fontUi_, 11);
        ctx->setFontColor(col(255, 255, 255));
        ctx->drawString(modalInput_.c_str(), CRect(ir.left + 6, ir.top + 2, ir.right - 6, ir.bottom - 2), kLeftText);
        if (!modalMessage_.empty()) {
            ctx->setFont(fontSmall_, 10);
            ctx->setFontColor(col(255, 196, 150));
            ctx->drawString(modalMessage_.c_str(), CRect(panel.left + 14, panel.top + 96, panel.right - 14, panel.top + 132), kLeftText);
        }
        const CRect bOk(panel.left + 172, panel.bottom - 34, panel.left + 230, panel.bottom - 12);
        const CRect bCancel(panel.left + 238, panel.bottom - 34, panel.left + 296, panel.bottom - 12);
        drawToolbarButton(ctx, bOk, -1, false);
        ctx->setFont(fontUi_, 11);
        ctx->setFontColor(col(255, 255, 255));
        ctx->drawString(renaming ? "rename" : "save", bOk, kCenterText);
        drawToolbarButton(ctx, bCancel, -1, false);
        ctx->setFont(fontUi_, 11);
        ctx->setFontColor(col(255, 255, 255));
        ctx->drawString("cancel", bCancel, kCenterText);
    } else if (modal_ == Modal::Load) {
        ctx->drawString("load preset", CRect(panel.left + 14, panel.top + 10, panel.right - 14, panel.top + 32), kLeftText);
        const int n = static_cast<int>(presets_.size());
        const int rowH = 20;
        const int maxRows = 7;
        const int visible = std::min(n, maxRows);
        modalListScroll_ = std::max(0, std::min(modalListScroll_, std::max(0, n - maxRows)));
        const CRect list = loadListRect(visible);
        fillRound(ctx, list, 1, col(15, 35, 63));
        strokeRound(ctx, list, 1, col(8, 26, 49), 1);
        for (int row = 0; row < visible; ++row) {
            const int idx = modalListScroll_ + row;
            const Preset& p = presets_[static_cast<size_t>(idx)];
            const CRect rr(list.left + 1, list.top + 2 + row * rowH, list.right - 1, list.top + 2 + (row + 1) * rowH);
            if (p.id == presetId_) {
                ctx->setFillColor(col(30, 65, 111));
                ctx->drawRect(rr, kDrawFilled);
            }
            ctx->setFont(fontUi_, 11);
            ctx->setFontColor(col(225, 238, 255));
            if (p.factory) {
                ctx->drawString(fitUiText(ctx, p.name, rr.getWidth() - 16.0).c_str(),
                                CRect(rr.left + 8, rr.top, rr.right - 8, rr.bottom), kLeftText);
            } else {
                const CRect ren = loadRowRenRect(list, row);
                const CRect del = loadRowDelRect(list, row);
                ctx->setFont(fontUi_, 11);
                ctx->setFontColor(col(225, 238, 255));
                ctx->drawString(fitUiText(ctx, p.name, ren.left - rr.left - 12.0).c_str(),
                                CRect(rr.left + 8, rr.top, ren.left - 4, rr.bottom), kLeftText);
                for (int b = 0; b < 2; ++b) {
                    const CRect br = b == 0 ? ren : del;
                    drawToolbarButton(ctx, br, -1, false);
                    ctx->setFont(fontSmall_, 10);
                    ctx->setFontColor(col(255, 255, 255));
                    ctx->drawString(b == 0 ? "ren" : "del", br, kCenterText);
                }
            }
        }
        const CRect bCancel(panel.right - 80, panel.bottom - 32, panel.right - 20, panel.bottom - 10);
        drawToolbarButton(ctx, bCancel, -1, false);
        ctx->setFont(fontUi_, 11);
        ctx->setFontColor(col(255, 255, 255));
        ctx->drawString("close", bCancel, kCenterText);
    } else if (modal_ == Modal::ConfirmDelete) {
        ctx->drawString("delete preset", CRect(panel.left + 14, panel.top + 10, panel.right - 14, panel.top + 32), kLeftText);
        std::string name = "preset";
        if (modalPresetIndex_ >= 0 && modalPresetIndex_ < static_cast<int>(presets_.size()))
            name = presets_[static_cast<size_t>(modalPresetIndex_)].name;
        ctx->setFont(fontUi_, 11);
        ctx->setFontColor(col(213, 229, 249));
        const auto lines = wrapUiText(ctx, "Delete \"" + name + "\"? This cannot be undone.", panel.getWidth() - 28.0);
        double y = panel.top + 48.0;
        for (const auto& line : lines) {
            ctx->drawString(line.c_str(), CRect(panel.left + 14, y, panel.right - 14, y + 16.0), kLeftText);
            y += 16.0;
        }
        if (!modalMessage_.empty()) {
            ctx->setFont(fontSmall_, 10);
            ctx->setFontColor(col(255, 196, 150));
            ctx->drawString(modalMessage_.c_str(), CRect(panel.left + 14, panel.top + 112, panel.right - 14, panel.top + 144), kLeftText);
        }
        const CRect bDelete(panel.left + 172, panel.bottom - 34, panel.left + 230, panel.bottom - 12);
        const CRect bCancel(panel.left + 238, panel.bottom - 34, panel.left + 296, panel.bottom - 12);
        drawToolbarButton(ctx, bDelete, -1, false);
        ctx->setFont(fontUi_, 11);
        ctx->setFontColor(col(255, 255, 255));
        ctx->drawString("delete", bDelete, kCenterText);
        drawToolbarButton(ctx, bCancel, -1, false);
        ctx->setFont(fontUi_, 11);
        ctx->setFontColor(col(255, 255, 255));
        ctx->drawString("cancel", bCancel, kCenterText);
    } else if (modal_ == Modal::Help) {
        ctx->drawString("help", CRect(panel.left + 14, panel.top + 10, panel.right - 14, panel.top + 32), kLeftText);
        const char* paras[] = {
            "One syllable is sung per MIDI note. After the last syllable, the text wraps back to the first.",
            "Undo and Redo apply only to the active tab: Text and Synth keep separate histories.",
            "While playback is running, editing is locked.",
        };
        ctx->setFont(fontSmall_, 10);
        ctx->setFontColor(col(213, 229, 249));
        const double wrapW = panel.getWidth() - 28.0;
        const double lineH = 13.5;
        const double minY = panel.top + 38.0;
        const double maxY = panel.bottom - 42.0;
        std::vector<std::string> wrapped;
        for (const char* para : paras) {
            if (!wrapped.empty()) wrapped.push_back(std::string());
            const auto part = wrapUiText(ctx, para, wrapW);
            wrapped.insert(wrapped.end(), part.begin(), part.end());
        }
        // Guard against unexpectedly long translations: use the available
        // height and truncate only if it would collide with the close button.
        const int maxLines = std::max(1, static_cast<int>((maxY - minY) / lineH));
        if (static_cast<int>(wrapped.size()) > maxLines) wrapped.resize(static_cast<size_t>(maxLines));
        double y = minY;
        for (const auto& line : wrapped) {
            if (!line.empty())
                ctx->drawString(line.c_str(), CRect(panel.left + 14, y, panel.right - 14, y + lineH), kLeftText);
            y += lineH;
        }
        const CRect bClose(panel.right - 80, panel.bottom - 32, panel.right - 20, panel.bottom - 10);
        drawToolbarButton(ctx, bClose, -1, false);
        ctx->setFont(fontUi_, 11);
        ctx->setFontColor(col(255, 255, 255));
        ctx->drawString("close", bClose, kCenterText);
    }
}

// ---------------- mouse ----------------
void PedalView::onMouseDownEvent(MouseDownEvent& event) {
    if (!event.buttonState.isLeft()) return;
    const CPoint p = event.mousePosition;
    if (getFrame()) getFrame()->setFocusView(this);
    event.consumed = true;

    if (locked() && modal_ != Modal::None && modal_ != Modal::Save && modal_ != Modal::Help) {
        modal_ = Modal::None;
        modalPresetIndex_ = -1;
        modalMessage_.clear();
        invalid();
        return;
    }

    if (modal_ != Modal::None) {
        const CRect panel = modal_ == Modal::Help ? CRect(50, 70, 410, 430) : CRect(78, 140, 382, 350);
        if (modal_ == Modal::Save || modal_ == Modal::Rename) {
            const CRect bOk(panel.left + 172, panel.bottom - 34, panel.left + 230, panel.bottom - 12);
            const CRect bCancel(panel.left + 238, panel.bottom - 34, panel.left + 296, panel.bottom - 12);
            if (bOk.pointInside(p)) {
                commitNameModal();
            } else if (bCancel.pointInside(p)) {
                modal_ = modal_ == Modal::Rename && !locked() ? Modal::Load : Modal::None;
                modalPresetIndex_ = -1;
                modalMessage_.clear();
                modalSelectAll_ = false;
                invalid();
            }
            return;
        }
        if (modal_ == Modal::ConfirmDelete) {
            const CRect bDelete(panel.left + 172, panel.bottom - 34, panel.left + 230, panel.bottom - 12);
            const CRect bCancel(panel.left + 238, panel.bottom - 34, panel.left + 296, panel.bottom - 12);
            if (bDelete.pointInside(p)) {
                commitDeleteModal();
            } else if (bCancel.pointInside(p)) {
                modal_ = locked() ? Modal::None : Modal::Load;
                modalPresetIndex_ = -1;
                modalMessage_.clear();
                invalid();
            }
            return;
        }
        if (modal_ == Modal::Load) {
            const int n = static_cast<int>(presets_.size());
            const int rowH = 20;
            const int visible = std::min(n, 7);
            const CRect list = loadListRect(visible);
            const CRect bCancel(panel.right - 80, panel.bottom - 32, panel.right - 20, panel.bottom - 10);
            if (bCancel.pointInside(p)) {
                modal_ = Modal::None;
                invalid();
                return;
            }
            if (list.pointInside(p)) {
                const int row = static_cast<int>((p.y - (list.top + 2)) / rowH);
                const int idx = modalListScroll_ + row;
                if (row >= 0 && row < visible && idx < n) {
                    const Preset& pr = presets_[static_cast<size_t>(idx)];
                    if (!pr.factory) {
                        if (loadRowRenRect(list, row).pointInside(p)) {
                            openRenameModal(idx);
                            return;
                        }
                        if (loadRowDelRect(list, row).pointInside(p)) {
                            openDeleteModal(idx);
                            return;
                        }
                    }
                    modal_ = Modal::None;
                    applyPreset(idx);
                }
            }
            return;
        }
        if (modal_ == Modal::Help) {
            const CRect bClose(panel.right - 80, panel.bottom - 32, panel.right - 20, panel.bottom - 10);
            if (bClose.pointInside(p) || !panel.pointInside(p)) {
                modal_ = Modal::None;
                invalid();
            }
            return;
        }
    }

    if (locked()) {
        // While the transport is playing only tabs, Save and Help are interactive.
        presetMenuOpen_ = false;
        for (int i = 0; i < 2; ++i) {
            if (tabRect(i).pointInside(p)) {
                activeTab_ = i;
                textFocused_ = false;
                invalid();
                return;
            }
        }
        if (toolbarRect(5).pointInside(p)) openSaveModal();
        else if (toolbarRect(6).pointInside(p)) {
            modal_ = Modal::Help;
            invalid();
        }
        return;
    }

    if (presetMenuOpen_) {
        const int n = static_cast<int>(presets_.size());
        const int rowH = 20;
        const int visible = std::min(n, 14);
        const CRect r(16, 68, 444, 68 + 6 + visible * rowH);
        const CRect bar(16, 44, 444, 68);
        if (r.pointInside(p)) {
            const int row = static_cast<int>((p.y - (r.top + 3)) / rowH);
            const int idx = presetMenuScroll_ + row;
            if (row >= 0 && row < visible && idx < n) applyPreset(idx);
            return;
        }
        presetMenuOpen_ = false;
        invalid();
        if (bar.pointInside(p)) return;
    }

    // toolbar
    for (int b = 0; b < 7; ++b) {
        if (!toolbarRect(b).pointInside(p)) continue;
        if (b == 0) { if (activeTab_ == 0) textUndoRedo(-1); else synthUndoRedo(-1); }
        else if (b == 1) { if (activeTab_ == 0) textUndoRedo(1); else synthUndoRedo(1); }
        else if (b == 2) selectPresetRelative(-1);
        else if (b == 3) selectPresetRelative(1);
        else if (b == 4) {
            modal_ = Modal::Load;
            modalListScroll_ = 0;
            invalid();
        } else if (b == 5) {
            openSaveModal();
        } else if (b == 6) {
            modal_ = Modal::Help;
            invalid();
        }
        return;
    }
    if (CRect(16, 44, 444, 68).pointInside(p)) {
        presetMenuOpen_ = !presetMenuOpen_;
        presetMenuScroll_ = 0;
        if (presetMenuOpen_) {
            for (int i = 0; i < static_cast<int>(presets_.size()); ++i)
                if (presets_[static_cast<size_t>(i)].id == presetId_ && i >= 14)
                    presetMenuScroll_ = i - 6;
        }
        invalid();
        return;
    }
    for (int i = 0; i < 2; ++i) {
        if (tabRect(i).pointInside(p)) {
            activeTab_ = i;
            presetMenuOpen_ = false;
            textFocused_ = (i == 0);
            invalid();
            return;
        }
    }
    if (activeTab_ == 0) {
        const CRect tr = textRect();
        if (tr.pointInside(p)) {
            textFocused_ = true;
            const size_t pos = byteAtPoint(p);
            anchor_ = caret_ = pos;
            drag_ = Drag::Text;
            invalid();
        } else {
            textFocused_ = false;
            invalid();
        }
        return;
    }
    // synth tab
    for (int i = 0; i < 5; ++i) {
        if (knobRect(i).pointInside(p)) {
            drag_ = Drag::Knob;
            dragKnob_ = i;
            dragStartY_ = p.y;
            dragStartValue_ = i == 0 ? options_.accent * 100.0
                            : (i == 1 ? options_.glideMs
                            : (i == 2 ? options_.vibratoRateHz
                            : (i == 3 ? options_.vibratoDepthCents : options_.microCents)));
            activeEditTag_ = knobParamTag(i);
            plugin_->uiBeginEdit(activeEditTag_);
            return;
        }
    }
    for (int which = 0; which < 2; ++which) {
        const CRect sr = sliderRect(which);
        if (CRect(36, sr.top + 2, 424, sr.bottom - 2).pointInside(p)) {
            drag_ = which == 0 ? Drag::SliderHit : Drag::SliderLead;
            activeEditTag_ = sliderParamTag(which);
            plugin_->uiBeginEdit(activeEditTag_);
            const double trackL = 52.0, trackR = 408.0;
            const double norm = std::max(0.0, std::min(1.0, (p.x - trackL) / (trackR - trackL)));
            if (which == 0) options_.hitOffsetMs = std::round(-50.0 + 100.0 * norm);
            else options_.consonantLeadMs = std::round(20.0 + 70.0 * norm);
            applyOptionsFromUi();
            return;
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (toggleRect(i).pointInside(p)) {
            const ParamID tag = toggleParamTag(i);
            plugin_->uiBeginEdit(tag);
            if (i == 0) options_.eq = !options_.eq;
            else if (i == 1) options_.perf = !options_.perf;
            else options_.protectConsonants = !options_.protectConsonants;
            applyOptionsFromUi();
            pushSynthHistory();
            plugin_->uiEndEdit(tag);
            return;
        }
    }
}

void PedalView::onMouseMoveEvent(MouseMoveEvent& event) {
    if (locked()) return;
    if (!event.buttonState.isLeft()) return;
    const CPoint p = event.mousePosition;
    if (drag_ == Drag::Text) {
        const size_t pos = byteAtPoint(p);
        if (pos != caret_) {
            caret_ = pos;
            invalidRect(CRect(26, 123, 434, 470));
        }
    } else if (drag_ == Drag::Knob && dragKnob_ >= 0) {
        struct Cfg { double min, max, step; } cfg[5] = {
            {0, 100, 1}, {0, 120, 1}, {3, 8, 0.1}, {0, 60, 1}, {0, 8, 0.5}
        };
        const int i = dragKnob_;
        double v = dragStartValue_ + (dragStartY_ - p.y) * (cfg[i].max - cfg[i].min) / 160.0;
        v = std::max(cfg[i].min, std::min(cfg[i].max, std::round(v / cfg[i].step) * cfg[i].step));
        if (i == 0) options_.accent = v / 100.0;
        else if (i == 1) options_.glideMs = v;
        else if (i == 2) options_.vibratoRateHz = v;
        else if (i == 3) options_.vibratoDepthCents = v;
        else if (i == 4) options_.microCents = v;
        applyOptionsFromUi();
    } else if (drag_ == Drag::SliderHit || drag_ == Drag::SliderLead) {
        const double trackL = 52.0, trackR = 408.0;
        const double norm = std::max(0.0, std::min(1.0, (p.x - trackL) / (trackR - trackL)));
        if (drag_ == Drag::SliderHit) options_.hitOffsetMs = std::round(-50.0 + 100.0 * norm);
        else options_.consonantLeadMs = std::round(20.0 + 70.0 * norm);
        applyOptionsFromUi();
    }
}

void PedalView::onMouseUpEvent(MouseUpEvent& event) {
    (void)event;
    if (drag_ == Drag::Knob || drag_ == Drag::SliderHit || drag_ == Drag::SliderLead) {
        pushSynthHistory();
        if (activeEditTag_ != 0) plugin_->uiEndEdit(activeEditTag_);
        activeEditTag_ = 0;
    }
    drag_ = Drag::None;
    dragKnob_ = -1;
}

void PedalView::onMouseCancelEvent(MouseCancelEvent& event) {
    (void)event;
    if (drag_ == Drag::Knob) {
        // restore the value at drag start
        if (dragKnob_ == 0) options_.accent = dragStartValue_ / 100.0;
        else if (dragKnob_ == 1) options_.glideMs = dragStartValue_;
        else if (dragKnob_ == 2) options_.vibratoRateHz = dragStartValue_;
        else if (dragKnob_ == 3) options_.vibratoDepthCents = dragStartValue_;
        else if (dragKnob_ == 4) options_.microCents = dragStartValue_;
        applyOptionsFromUi();
    }
    if ((drag_ == Drag::Knob || drag_ == Drag::SliderHit || drag_ == Drag::SliderLead) &&
        activeEditTag_ != 0) {
        plugin_->uiEndEdit(activeEditTag_);
        activeEditTag_ = 0;
    }
    drag_ = Drag::None;
    dragKnob_ = -1;
}

void PedalView::onMouseWheelEvent(MouseWheelEvent& event) {
    if (locked()) return;
    const int dir = event.deltaY > 0 ? -1 : 1;
    if (modal_ == Modal::Load && !presets_.empty()) {
        const int maxRows = 7;
        modalListScroll_ = std::max(0, std::min(static_cast<int>(presets_.size()) - maxRows,
                                              modalListScroll_ + dir));
        invalid();
        event.consumed = true;
    } else if (presetMenuOpen_ && !presets_.empty()) {
        const int maxRows = 14;
        presetMenuScroll_ = std::max(0, std::min(static_cast<int>(presets_.size()) - maxRows,
                                              presetMenuScroll_ + dir));
        invalid();
        event.consumed = true;
    }
}

// ---------------- keyboard ----------------
void PedalView::onKeyboardEvent(KeyboardEvent& event) {
    if (event.type != EventType::KeyDown) return;
    const bool ctrl = event.modifiers.has(ModifierKey::Control);
    if (modal_ != Modal::None) {
        if (modal_ == Modal::Save || modal_ == Modal::Rename) {
            if (event.virt == VirtualKey::Escape) {
                modal_ = modal_ == Modal::Rename && !locked() ? Modal::Load : Modal::None;
                modalPresetIndex_ = -1;
                modalMessage_.clear();
                modalSelectAll_ = false;
                invalid();
            } else if (event.virt == VirtualKey::Return || event.virt == VirtualKey::Enter) {
                commitNameModal();
            } else if (ctrl && (event.character == 'a' || event.character == 'A' || event.character == 1)) {
                if (!modalInput_.empty()) modalSelectAll_ = true;
                invalid();
            } else if (ctrl && (event.character == 'v' || event.character == 'V' || event.character == 22)) {
                auto str = CClipboard::getString();
                if (str) {
                    std::string clean;
                    for (char c : str->getString()) if (c != '\r' && c != '\n') clean.push_back(c);
                    if (modalSelectAll_) { modalInput_.clear(); modalSelectAll_ = false; }
                    modalInput_ += clean;
                    invalid();
                }
            } else if (ctrl) {
                // ignore other shortcuts in the name field
            } else if (event.virt == VirtualKey::Back) {
                if (modalSelectAll_) {
                    modalInput_.clear();
                    modalSelectAll_ = false;
                } else if (!modalInput_.empty()) {
                    modalInput_.erase(prevChar(modalInput_, modalInput_.size()));
                }
                invalid();
            } else {
                char32_t typed = 0;
                if (!typedCharacter(event, typed)) {
                    event.consumed = true;
                    return;
                }
                if (modalSelectAll_) { modalInput_.clear(); modalSelectAll_ = false; }
                modalInput_ += encodeUtf8(typed);
                invalid();
            }
            event.consumed = true;
            return;
        }
        if (modal_ == Modal::ConfirmDelete) {
            if (event.virt == VirtualKey::Escape) {
                modal_ = locked() ? Modal::None : Modal::Load;
                modalPresetIndex_ = -1;
                modalMessage_.clear();
                invalid();
            } else if (event.virt == VirtualKey::Return || event.virt == VirtualKey::Enter) {
                commitDeleteModal();
            }
            event.consumed = true;
            return;
        }
        if (modal_ == Modal::Help) {
            // Help never edits the synth, so it also closes normally while playing.
            if (event.virt == VirtualKey::Escape || event.virt == VirtualKey::Return || event.virt == VirtualKey::Enter) {
                modal_ = Modal::None;
                invalid();
            }
            event.consumed = true;
            return;
        }
        if (locked()) {
            modal_ = Modal::None;
            modalPresetIndex_ = -1;
            modalMessage_.clear();
            invalid();
            event.consumed = true;
            return;
        }
        if (event.virt == VirtualKey::Escape || event.virt == VirtualKey::Return || event.virt == VirtualKey::Enter) {
            modal_ = Modal::None;
            modalMessage_.clear();
            invalid();
        }
        event.consumed = true;
        return;
    }
    if (presetMenuOpen_ && event.virt == VirtualKey::Escape) {
        presetMenuOpen_ = false;
        invalid();
        event.consumed = true;
        return;
    }
    if (locked()) {
        // No undo/redo, typing or shortcuts while the song is playing.
        event.consumed = true;
        return;
    }
    if (ctrl && (event.character == 'z' || event.character == 'Z' || event.character == 26)) {
        if (activeTab_ == 0) textUndoRedo(-1); else synthUndoRedo(-1);
        event.consumed = true;
        return;
    }
    if (ctrl && (event.character == 'y' || event.character == 'Y' || event.character == 25)) {
        if (activeTab_ == 0) textUndoRedo(1); else synthUndoRedo(1);
        event.consumed = true;
        return;
    }
    if (activeTab_ != 0) return;
    char32_t typed = 0;
    const bool hasTyped = typedCharacter(event, typed);
    if (!textFocused_) {
        if (hasTyped) textFocused_ = true;
        else return;
    }
    const bool shift = event.modifiers.has(ModifierKey::Shift);
    const size_t selA = std::min(anchor_, caret_), selB = std::max(anchor_, caret_);
    auto afterEdit = [&]() {
        caretVisible_ = true;
        lastCaretBlink_ = nowMs();
        applyTextToUi();
    };
    if (ctrl && (event.character == 'a' || event.character == 'A' || event.character == 1)) {
        anchor_ = 0;
        caret_ = text_.size();
        invalid();
        event.consumed = true;
        return;
    }
    if (ctrl && (event.character == 'c' || event.character == 'C' || event.character == 3)) {
        if (selA != selB) CClipboard::setString(text_.substr(selA, selB - selA).c_str());
        event.consumed = true;
        return;
    }
    if (ctrl && (event.character == 'x' || event.character == 'X' || event.character == 24)) {
        if (selA != selB) {
            CClipboard::setString(text_.substr(selA, selB - selA).c_str());
            deleteSelection();
            pushTextHistory(2);
            afterEdit();
        }
        event.consumed = true;
        return;
    }
    if (ctrl && (event.character == 'v' || event.character == 'V' || event.character == 22)) {
        auto str = CClipboard::getString();
        if (str) {
            std::string s = str->getString();
            std::string clean;
            for (char c : s) if (c != '\r') clean.push_back(c);
            if (!clean.empty()) {
                insertText(clean);
                pushTextHistory(1);
                afterEdit();
            }
        }
        event.consumed = true;
        return;
    }
    if (event.virt == VirtualKey::Left) {
        moveCaret(prevChar(text_, caret_), shift);
    } else if (event.virt == VirtualKey::Right) {
        moveCaret(nextChar(text_, caret_), shift);
    } else if (event.virt == VirtualKey::Up) {
        const int kind = lastTextEditKind_;
        (void)kind;
        moveVertical(-1, shift);
    } else if (event.virt == VirtualKey::Down) {
        moveVertical(1, shift);
    } else if (event.virt == VirtualKey::Home) {
        size_t li = 0;
        xOfByte(caret_, &li);
        moveCaret(lines_.empty() ? 0 : lines_[li].begin, shift);
    } else if (event.virt == VirtualKey::End) {
        size_t li = 0;
        xOfByte(caret_, &li);
        moveCaret(lines_.empty() ? text_.size() : lines_[li].end, shift);
    } else if (event.virt == VirtualKey::Back) {
        if (selA != selB) {
            deleteSelection();
        } else if (caret_ > 0) {
            const size_t p = prevChar(text_, caret_);
            text_.erase(p, caret_ - p);
            caret_ = anchor_ = p;
        } else {
            event.consumed = true;
            return;
        }
        lastTextEditKind_ = 2;
        pushTextHistory(2);
        afterEdit();
    } else if (event.virt == VirtualKey::Delete) {
        if (selA != selB) {
            deleteSelection();
        } else if (caret_ < text_.size()) {
            const size_t p = nextChar(text_, caret_);
            text_.erase(caret_, p - caret_);
        } else {
            event.consumed = true;
            return;
        }
        lastTextEditKind_ = 2;
        pushTextHistory(2);
        afterEdit();
    } else if (event.virt == VirtualKey::Return || event.virt == VirtualKey::Enter) {
        insertText("\n");
        lastTextEditKind_ = 1;
        pushTextHistory(1);
        afterEdit();
    } else if (hasTyped) {
        insertText(encodeUtf8(typed));
        lastTextEditKind_ = 1;
        pushTextHistory(1);
        afterEdit();
    }
    event.consumed = true;
}

}  // namespace Vst
}  // namespace Steinberg
