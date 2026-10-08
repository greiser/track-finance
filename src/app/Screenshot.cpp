#include "Screenshot.h"

#include <wx/msw/wrapwin.h>

#include <wx/app.h>
#include <wx/bitmap.h>
#include <wx/dcclient.h>
#include <wx/dcmemory.h>
#include <wx/dcscreen.h>
#include <wx/filename.h>
#include <wx/timer.h>

#include <cstdio>
#include <vector>

#include "MainFrame.h"
#include "OfxImport.h"
#include "Theme.h"
#include "ViewBase.h"

namespace shot {

bool resolve(const std::string& view, const std::string& stateOverride, AppContext& ctx, NavRequest& r) {
    r = NavRequest();
    if (view == "accounts") r.view = ViewId::Accounts;
    else if (view == "register") { r.view = ViewId::Register; r.state = "top"; }
    else if (view == "register_entry") { r.view = ViewId::Register; r.state = "entry"; }
    else if (view == "budget") r.view = ViewId::Budget;
    else if (view == "reports_spending") { r.view = ViewId::Reports; r.state = "spending"; }
    else if (view == "reports_income") { r.view = ViewId::Reports; r.state = "income_expense"; }
    else if (view == "reports_networth") { r.view = ViewId::Reports; r.state = "networth"; }
    else if (view == "import") { r.view = ViewId::Import; r.state = "preview"; }
    else if (view == "reconcile") {
        r.view = ViewId::Reconcile;
        // Pre-step: import the September statement so the reconcile screen shows a realistic,
        // bank-matched state (operates on the in-memory copy; the --db file is never modified).
        wxString ofx = wxFileName(ctx.dataDir, "checking_sep.ofx").GetFullPath();
        if (wxFileExists(ofx)) {
            auto sts = tf::parseOfxFile(theme::s8(ofx));
            if (auto acct = tf::findAccountForStatement(*ctx.ledger, sts.front())) {
                tf::applyOfxImport(*ctx.ledger, tf::planOfxImport(*ctx.ledger, *acct, sts.front()));
                r.accountId = *acct;
            }
        }
    } else {
        return false;
    }
    if (!stateOverride.empty()) r.state = stateOverride;
    return true;
}

wxImage captureClient(wxWindow* win) {
    HWND hwnd = static_cast<HWND>(win->GetHWND());
    RECT rc;
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return wxImage();
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    // PW_CLIENTONLY | PW_RENDERFULLCONTENT: works even if partially occluded.
    BOOL ok = PrintWindow(hwnd, mem, 0x1 | 0x2);
    if (!ok) {
        POINT pt{0, 0};
        ClientToScreen(hwnd, &pt);
        BitBlt(mem, 0, 0, w, h, screen, pt.x, pt.y, SRCCOPY);
    }
    SelectObject(mem, old);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4);
    GetDIBits(mem, bmp, 0, h, px.data(), &bi, DIB_RGB_COLORS);
    wxImage img(w, h, false);
    unsigned char* dst = img.GetData();
    for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i) {
        dst[i * 3 + 0] = px[i * 4 + 2];
        dst[i * 3 + 1] = px[i * 4 + 1];
        dst[i * 3 + 2] = px[i * 4 + 0];
    }
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return img;
}

namespace {
class ShotTimer : public wxTimer {
public:
    ShotTimer(MainFrame* f, std::string out, int* code) : frame_(f), out_(std::move(out)), code_(code) {}
    void Notify() override {
        frame_->Raise();
        frame_->Refresh();
        frame_->Update();
        wxTheApp->ProcessPendingEvents();
        wxImage img = captureClient(frame_);
        bool ok = img.IsOk() && img.SaveFile(wxString::FromUTF8(out_), wxBITMAP_TYPE_PNG);
        if (ok) std::printf("shot=%s size=%dx%d\n", out_.c_str(), img.GetWidth(), img.GetHeight());
        else std::fprintf(stderr, "capture/save failed: %s\n", out_.c_str());
        std::fflush(stdout);
        *code_ = ok ? 0 : 1;
        frame_->Close(true);
        delete this;
    }

private:
    MainFrame* frame_;
    std::string out_;
    int* code_;
};
}  // namespace

void run(MainFrame* frame, AppContext& ctx, const std::string& view, const std::string& state, const std::string& out, int* exitCode) {
    NavRequest req;
    if (!resolve(view, state, ctx, req)) {
        std::fprintf(stderr, "unknown --shot view '%s'\n", view.c_str());
        *exitCode = 2;
        frame->Close(true);
        return;
    }
    // resolve() may have changed the ledger (pre-step): refresh sidebar/views before navigating.
    frame->OnLedgerChanged();
    frame->NavigateTo(req);  // applies req.state
    frame->Layout();
    auto* t = new ShotTimer(frame, out, exitCode);
    t->StartOnce(600);
}

}  // namespace shot
