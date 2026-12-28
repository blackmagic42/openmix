// The part of WebView2 that webview.cpp uses (owner: app). Its SDK would be a
// download; the runtime itself is a part of Windows, and an interface that it
// publishes never changes: an identifier, then methods in a fixed order. The
// names are those of Microsoft, without "ICoreWebView2".
#pragma once

#include "sys/win/win.h"

#include <unknwn.h>

#include <functional>

namespace omapp::webview2 {

// `Count` methods without a use here: they only hold their place.
template <class Base, int Count>
struct Skip : Skip<Base, Count - 1> {
  virtual void STDMETHODCALLTYPE skipped(Skip*) = 0;
};
template <class Base>
struct Skip<Base, 0> : Base {};

// Given to the runtime, which calls it once for an answer, each time for an event.
template <class... Args>
struct Called : IUnknown {
  using Work = std::function<void(Args...)>;
  STDMETHOD(Invoke)(Args... args) PURE;
};

using Token = INT64;  // of an event that is listened to

// ---- what the events tell --------------------------------------------------------
struct __declspec(uuid("C10E7F7B-B585-46F0-A623-8BEFBF3E4EE0")) Deferral : IUnknown {
  STDMETHOD(Complete)() PURE;
};
struct __declspec(uuid("5B495469-E119-438A-9B18-7604F25F2E49")) NavigationStartingEventArgs : IUnknown {
  STDMETHOD(get_Uri)(LPWSTR* uri) PURE;
  STDMETHOD(get_IsUserInitiated)(BOOL* yes) PURE;
  STDMETHOD(get_IsRedirected)(BOOL* yes) PURE;
  STDMETHOD(get_RequestHeaders)(IUnknown** headers) PURE;
  STDMETHOD(get_Cancel)(BOOL* yes) PURE;
  STDMETHOD(put_Cancel)(BOOL yes) PURE;
};
struct __declspec(uuid("5EAF559F-B46E-4397-8860-E422F287FF1E")) WindowFeatures : IUnknown {
  STDMETHOD(get_HasPosition)(BOOL* yes) PURE;
  STDMETHOD(get_HasSize)(BOOL* yes) PURE;
  STDMETHOD(get_Left)(UINT32* v) PURE;
  STDMETHOD(get_Top)(UINT32* v) PURE;
  STDMETHOD(get_Height)(UINT32* v) PURE;
  STDMETHOD(get_Width)(UINT32* v) PURE;
};
struct WebView;
struct __declspec(uuid("34ACB11C-FC37-4418-9132-F9C21D1EAFB9")) NewWindowRequestedEventArgs : IUnknown {
  STDMETHOD(get_Uri)(LPWSTR* uri) PURE;
  STDMETHOD(put_NewWindow)(WebView* view) PURE;
  STDMETHOD(get_NewWindow)(WebView** view) PURE;
  STDMETHOD(put_Handled)(BOOL yes) PURE;
  STDMETHOD(get_Handled)(BOOL* yes) PURE;
  STDMETHOD(get_IsUserInitiated)(BOOL* yes) PURE;
  STDMETHOD(GetDeferral)(Deferral** deferral) PURE;
  STDMETHOD(get_WindowFeatures)(WindowFeatures** features) PURE;
};
struct __declspec(uuid("8155A9A4-1474-4A86-8CAE-151B0FA6B8CA")) ProcessFailedEventArgs : IUnknown {
  STDMETHOD(get_ProcessFailedKind)(int* kind) PURE;
};
constexpr int kBrowserExited = 0, kPageExited = 1;
struct __declspec(uuid("973AE2EF-FF18-4894-8FB2-3C758F046810")) PermissionRequestedEventArgs : Skip<IUnknown, 4> {
  STDMETHOD(put_State)(int state) PURE;
};
constexpr int kDeny = 2;
struct __declspec(uuid("E99BBE21-43E9-4544-A732-282764EAFA60")) DownloadStartingEventArgs : Skip<IUnknown, 2> {
  STDMETHOD(put_Cancel)(BOOL yes) PURE;
};

// ---- the session -----------------------------------------------------------------
struct __declspec(uuid("AD26D6BE-1486-43E6-BF87-A2034006CA21")) Cookie : IUnknown {
  STDMETHOD(get_Name)(LPWSTR* v) PURE;
  STDMETHOD(get_Value)(LPWSTR* v) PURE;
  STDMETHOD(put_Value)(LPCWSTR v) PURE;
  STDMETHOD(get_Domain)(LPWSTR* v) PURE;
  STDMETHOD(get_Path)(LPWSTR* v) PURE;
  STDMETHOD(get_Expires)(double* seconds) PURE;
  STDMETHOD(put_Expires)(double seconds) PURE;
  STDMETHOD(get_IsHttpOnly)(BOOL* yes) PURE;
  STDMETHOD(put_IsHttpOnly)(BOOL yes) PURE;
  STDMETHOD(get_SameSite)(int* kind) PURE;
  STDMETHOD(put_SameSite)(int kind) PURE;
  STDMETHOD(get_IsSecure)(BOOL* yes) PURE;
  STDMETHOD(put_IsSecure)(BOOL yes) PURE;
  STDMETHOD(get_IsSession)(BOOL* yes) PURE;
};
struct __declspec(uuid("F7F6F714-5D2A-43C6-9503-346ECE02D186")) CookieList : IUnknown {
  STDMETHOD(get_Count)(UINT* count) PURE;
  STDMETHOD(GetValueAtIndex)(UINT i, Cookie** cookie) PURE;
};
struct __declspec(uuid("5A4F5069-5C15-47C3-8646-F4DE1C116670")) GetCookiesCompletedHandler : Called<HRESULT, CookieList*> {};
struct __declspec(uuid("177CD9E7-B6F5-451A-94A0-5D7A3A4C4141")) CookieManager : Skip<IUnknown, 2> {
  STDMETHOD(GetCookies)(LPCWSTR uri, GetCookiesCompletedHandler* done) PURE;
  STDMETHOD(AddOrUpdateCookie)(Cookie* cookie) PURE;
  STDMETHOD(DeleteCookie)(Cookie* cookie) PURE;
  STDMETHOD(DeleteCookies)(LPCWSTR name, LPCWSTR uri) PURE;
  STDMETHOD(DeleteCookiesWithDomainAndPath)(LPCWSTR name, LPCWSTR domain, LPCWSTR path) PURE;
  STDMETHOD(DeleteAllCookies)() PURE;
};
struct __declspec(uuid("E9710A06-1D1D-49B2-8234-226F35846AE5")) ClearBrowsingDataCompletedHandler : Called<HRESULT> {};
struct __declspec(uuid("79110AD3-CD5D-4373-8BC3-C60658F17A5F")) Profile : Skip<IUnknown, 7> {};
struct __declspec(uuid("FA740D4B-5EAE-4344-A8AD-74BE31925397")) Profile2 : Skip<Profile, 2> {
  STDMETHOD(ClearBrowsingDataAll)(ClearBrowsingDataCompletedHandler* done) PURE;
};

// ---- the page --------------------------------------------------------------------
struct __declspec(uuid("9ADBE429-F36D-432B-9DDC-F8881FBD76E3")) NavigationStartingEventHandler : Called<WebView*, NavigationStartingEventArgs*> {};
struct __declspec(uuid("3C067F9F-5388-4772-8B48-79F7EF1AB37C")) SourceChangedEventHandler : Called<WebView*, IUnknown*> {};
struct __declspec(uuid("D33A35BF-1C49-4F98-93AB-006E0533FE1C")) NavigationCompletedEventHandler : Called<WebView*, IUnknown*> {};
struct __declspec(uuid("15E1C6A3-C72A-4DF3-91D7-D097FBEC6BFD")) PermissionRequestedEventHandler : Called<WebView*, PermissionRequestedEventArgs*> {};
struct __declspec(uuid("79E0AEA4-990B-42D9-AA1D-0FCC2E5BC7F1")) ProcessFailedEventHandler : Called<WebView*, ProcessFailedEventArgs*> {};
struct __declspec(uuid("D4C185FE-C81C-4989-97AF-2D3FA7AB5651")) NewWindowRequestedEventHandler : Called<WebView*, NewWindowRequestedEventArgs*> {};
struct __declspec(uuid("5C19E9E0-092F-486B-AFFA-CA8231913039")) WindowCloseRequestedEventHandler : Called<WebView*, IUnknown*> {};
struct __declspec(uuid("EFEDC989-C396-41CA-83F7-07F845A55724")) DownloadStartingEventHandler : Called<WebView*, DownloadStartingEventArgs*> {};

struct __declspec(uuid("E562E4F0-D7FA-43AC-8D71-C05150499F00")) Settings : Skip<IUnknown, 3> {
  STDMETHOD(put_IsWebMessageEnabled)(BOOL yes) PURE;
  STDMETHOD(get_AreDefaultScriptDialogsEnabled)(BOOL* yes) PURE;
  STDMETHOD(put_AreDefaultScriptDialogsEnabled)(BOOL yes) PURE;
  STDMETHOD(get_IsStatusBarEnabled)(BOOL* yes) PURE;
  STDMETHOD(put_IsStatusBarEnabled)(BOOL yes) PURE;
  STDMETHOD(get_AreDevToolsEnabled)(BOOL* yes) PURE;
  STDMETHOD(put_AreDevToolsEnabled)(BOOL yes) PURE;
  STDMETHOD(get_AreDefaultContextMenusEnabled)(BOOL* yes) PURE;
  STDMETHOD(put_AreDefaultContextMenusEnabled)(BOOL yes) PURE;
  STDMETHOD(get_AreHostObjectsAllowed)(BOOL* yes) PURE;
  STDMETHOD(put_AreHostObjectsAllowed)(BOOL yes) PURE;
};

struct WebViewHead : IUnknown {  // methods 0 to 5
  STDMETHOD(get_Settings)(Settings** settings) PURE;
  STDMETHOD(get_Source)(LPWSTR* uri) PURE;
  STDMETHOD(Navigate)(LPCWSTR uri) PURE;
  STDMETHOD(NavigateToString)(LPCWSTR html) PURE;
  STDMETHOD(add_NavigationStarting)(NavigationStartingEventHandler* handler, Token* token) PURE;
  STDMETHOD(remove_NavigationStarting)(Token token) PURE;
};
struct WebViewSource : Skip<WebViewHead, 2> {  // 8, 9
  STDMETHOD(add_SourceChanged)(SourceChangedEventHandler* handler, Token* token) PURE;
  STDMETHOD(remove_SourceChanged)(Token token) PURE;
};
struct WebViewCompleted : Skip<WebViewSource, 2> {  // 12, 13
  STDMETHOD(add_NavigationCompleted)(NavigationCompletedEventHandler* handler, Token* token) PURE;
  STDMETHOD(remove_NavigationCompleted)(Token token) PURE;
};
struct WebViewGuards : Skip<WebViewCompleted, 6> {  // 20 to 23
  STDMETHOD(add_PermissionRequested)(PermissionRequestedEventHandler* handler, Token* token) PURE;
  STDMETHOD(remove_PermissionRequested)(Token token) PURE;
  STDMETHOD(add_ProcessFailed)(ProcessFailedEventHandler* handler, Token* token) PURE;
  STDMETHOD(remove_ProcessFailed)(Token token) PURE;
};
struct WebViewReload : Skip<WebViewGuards, 4> {  // 28
  STDMETHOD(Reload)() PURE;
};
struct WebViewWindows : Skip<WebViewReload, 12> {  // 41, 42
  STDMETHOD(add_NewWindowRequested)(NewWindowRequestedEventHandler* handler, Token* token) PURE;
  STDMETHOD(remove_NewWindowRequested)(Token token) PURE;
};
struct __declspec(uuid("76ECEACB-0462-4D94-AC83-423A6793775E")) WebView : Skip<WebViewWindows, 13> {  // 56, 57
  STDMETHOD(add_WindowCloseRequested)(WindowCloseRequestedEventHandler* handler, Token* token) PURE;
  STDMETHOD(remove_WindowCloseRequested)(Token token) PURE;
};
struct __declspec(uuid("9E8F0CF8-E670-4B5E-B2BC-73E061E3184C")) WebView_2 : Skip<WebView, 5> {  // 58 to 64
  STDMETHOD(get_CookieManager)(CookieManager** manager) PURE;
  STDMETHOD(get_Environment)(IUnknown** environment) PURE;
};
struct __declspec(uuid("20D02D59-6DF2-42DC-BD06-F98A694B1302")) WebView_4 : Skip<WebView_2, 7> {  // 72, 73
  STDMETHOD(add_DownloadStarting)(DownloadStartingEventHandler* handler, Token* token) PURE;
  STDMETHOD(remove_DownloadStarting)(Token token) PURE;
};
struct __declspec(uuid("F75F09A8-667E-4983-88D6-C8773F315E84")) WebView_13 : Skip<WebView_4, 28> {  // 102
  STDMETHOD(get_Profile)(Profile** profile) PURE;
};

// ---- its window and its browser ----------------------------------------------------
struct __declspec(uuid("4D00C0D1-9434-4EB6-8078-8697A560334F")) Controller : IUnknown {
  STDMETHOD(get_IsVisible)(BOOL* yes) PURE;
  STDMETHOD(put_IsVisible)(BOOL yes) PURE;
  STDMETHOD(get_Bounds)(RECT* bounds) PURE;
  STDMETHOD(put_Bounds)(RECT bounds) PURE;
  STDMETHOD(get_ZoomFactor)(double* factor) PURE;
  STDMETHOD(put_ZoomFactor)(double factor) PURE;
  STDMETHOD(add_ZoomFactorChanged)(IUnknown* handler, Token* token) PURE;
  STDMETHOD(remove_ZoomFactorChanged)(Token token) PURE;
  STDMETHOD(SetBoundsAndZoomFactor)(RECT bounds, double factor) PURE;
  STDMETHOD(MoveFocus)(int reason) PURE;
  STDMETHOD(add_MoveFocusRequested)(IUnknown* handler, Token* token) PURE;
  STDMETHOD(remove_MoveFocusRequested)(Token token) PURE;
  STDMETHOD(add_GotFocus)(IUnknown* handler, Token* token) PURE;
  STDMETHOD(remove_GotFocus)(Token token) PURE;
  STDMETHOD(add_LostFocus)(IUnknown* handler, Token* token) PURE;
  STDMETHOD(remove_LostFocus)(Token token) PURE;
  STDMETHOD(add_AcceleratorKeyPressed)(IUnknown* handler, Token* token) PURE;
  STDMETHOD(remove_AcceleratorKeyPressed)(Token token) PURE;
  STDMETHOD(get_ParentWindow)(HWND* window) PURE;
  STDMETHOD(put_ParentWindow)(HWND window) PURE;
  STDMETHOD(NotifyParentWindowPositionChanged)() PURE;
  STDMETHOD(Close)() PURE;
  STDMETHOD(get_CoreWebView2)(WebView** view) PURE;
};
constexpr int kFocusByProgram = 0;

struct __declspec(uuid("12AAE616-8CCB-44EC-BCB3-EB1831881635")) ControllerOptions : IUnknown {
  STDMETHOD(get_ProfileName)(LPWSTR* name) PURE;
  STDMETHOD(put_ProfileName)(LPCWSTR name) PURE;
  STDMETHOD(get_IsInPrivateModeEnabled)(BOOL* yes) PURE;
  STDMETHOD(put_IsInPrivateModeEnabled)(BOOL yes) PURE;
};
struct __declspec(uuid("6C4819F3-C9B7-4260-8127-C9F5BDE7F68C")) CreateControllerCompletedHandler : Called<HRESULT, Controller*> {};

struct __declspec(uuid("B96D755E-0319-4E92-A296-23436F46A1FC")) Environment : Skip<IUnknown, 5> {};
struct __declspec(uuid("EE0EB9DF-6F12-46CE-B53F-3F47B9C928E0")) Environment10 : Skip<Environment, 12> {  // 17 to 19
  STDMETHOD(CreateCoreWebView2ControllerOptions)(ControllerOptions** options) PURE;
  STDMETHOD(CreateCoreWebView2ControllerWithOptions)(HWND parent, ControllerOptions* options, CreateControllerCompletedHandler* done) PURE;
};
struct __declspec(uuid("4E8A3389-C9D8-4BD2-B6B5-124FEE6CC14D")) CreateEnvironmentCompletedHandler : Called<HRESULT, Environment*> {};

// The entry of the runtime, in EmbeddedBrowserWebView.dll. Kind: 0 = the one of Windows.
using CreateEnvironment = HRESULT(STDAPICALLTYPE*)(bool checkRunning, int kind, PCWSTR folder, IUnknown* options, CreateEnvironmentCompletedHandler* done);

}  // namespace omapp::webview2
