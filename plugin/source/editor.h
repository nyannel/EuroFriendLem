#pragma once

#include "public.sdk/source/vst/vstguieditor.h"
#include "vstgui/vstgui.h"

namespace Steinberg {
namespace Vst {

class EuroFriendLem;
class PedalView;

class EuroFriendEditor : public VSTGUIEditor {
public:
    explicit EuroFriendEditor(EuroFriendLem* plugin);
    ~EuroFriendEditor() override;

    bool PLUGIN_API open(void* parent, const VSTGUI::PlatformType& platformType) override;
    void PLUGIN_API close() override;
    VSTGUI::CMessageResult notify(VSTGUI::CBaseObject* sender, const char* message) override;

private:
    EuroFriendLem* plugin_ = nullptr;
    PedalView* view_ = nullptr;
};

}  // namespace Vst
}  // namespace Steinberg
