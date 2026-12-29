// Extra compatibility declarations for building VSTGUI's Win32 backend with
// MinGW-w64 (Ubuntu's mingw-w64 11 headers are older than the Windows 10 SDK
// expected by VSTGUI).
#ifndef EURO_MINGW_VSTGUI_COMPAT_H
#define EURO_MINGW_VSTGUI_COMPAT_H
#include <locale>
#include <codecvt>

#if defined(__MINGW32__) && !defined(_MSC_VER)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dcomp.h>

#undef INTERFACE
#define INTERFACE IDCompositionVisual3
DECLARE_INTERFACE_IID_(IDCompositionVisual3, IDCompositionVisualDebug,
                       "2775F462-B6C1-4015-B0BE-B3E7D6A4976D")
{
    STDMETHOD(SetDepthMode)(THIS_ DCOMPOSITION_DEPTH_MODE mode) PURE;
    STDMETHOD(SetOffsetZ)(THIS_ float offsetZ) PURE;
    STDMETHOD(SetOffsetZ)(THIS_ IDCompositionAnimation* animation) PURE;
    STDMETHOD(SetOpacity)(THIS_ float opacity) PURE;
    STDMETHOD(SetOpacity)(THIS_ IDCompositionAnimation* animation) PURE;
    STDMETHOD(SetTransform)(THIS_ const D2D_MATRIX_4X4_F& matrix) PURE;
    STDMETHOD(SetTransform)(THIS_ IDCompositionTransform3D* transform) PURE;
    STDMETHOD(SetVisible)(THIS_ BOOL visible) PURE;
};
#ifdef __CRT_UUID_DECL
__CRT_UUID_DECL(IDCompositionVisual3, 0x2775f462, 0xb6c1, 0x4015, 0xb0, 0xbe, 0xb3, 0xe7, 0xd6, 0xa4, 0x97, 0x6d);
#endif
#endif  // __MINGW32__
#endif  // EURO_MINGW_VSTGUI_COMPAT_H
