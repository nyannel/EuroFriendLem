#include "plugin.h"

#include "pluginterfaces/base/fplatform.h"
#include "public.sdk/source/main/pluginfactory.h"
#include "projectversion.h"

#define stringPluginName "EuroFriend Lem"
#define stringCompanyName "EuroFriend"
#define stringCompanyWeb ""
#define stringCompanyEmail ""

namespace Steinberg {
namespace Vst {

static const FUID EuroFriendLemProcessorUID(0xE0F1E301, 0x4C4D2026, 0x9A7B5E11, 0x0C0FFEE1);

}  // namespace Vst
}  // namespace Steinberg

BEGIN_FACTORY_DEF(stringCompanyName, stringCompanyWeb, stringCompanyEmail)

    DEF_CLASS2(INLINE_UID_FROM_FUID(Steinberg::Vst::EuroFriendLemProcessorUID),
               PClassInfo::kManyInstances,
               kVstAudioEffectClass,
               stringPluginName,
               0,  // single component: not distributable
               "Instrument|Synth",
               FULL_VERSION_STR,
               kVstVersionString,
               Steinberg::Vst::EuroFriendLem::createInstance)

END_FACTORY
