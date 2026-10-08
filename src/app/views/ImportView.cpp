#include "views/ImportView.h"

#include <wx/choice.h>
#include <wx/dcbuffer.h>
#include <wx/dnd.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/msgdlg.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>

#include "QifImport.h"
#include "Widgets.h"

using theme::colors;
using theme::Font;

namespace {
constexpr int kRowH = 32;
constexpr int kSummaryH = 72;
}

class ImportCanvas : public wxScrolled<wxWindow> {
public:
    ImportCanvas(wxWindow* parent, ImportView* view, AppContext& ctx)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL), view_(view), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, kRowH);
        Bind(wxEVT_PAINT, &ImportCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            if (view_->GetStage() == ImportView::Stage::Empty && dropRect_.Contains(CalcUnscrolledPosition(e.GetPosition())))
                view_->ChooseFile();
        });
    }
    void Update() {
        int n = view_->Plan() ? static_cast<int>(view_->Plan()->items.size()) : 0;
        SetVirtualSize(-1, theme::kPadLarge * 2 + kSummaryH + 16 + 36 + n * kRowH + 24);
        Refresh();
    }

private:
    void Chip(wxDC& dc, int x, int cy, const wxString& s, const wxColour& bg, const wxColour& fg, int* outW = nullptr) {
        dc.SetFont(theme::font(Font::SmallBold));
        auto sz = dc.GetTextExtent(s);
        wxRect r(x, cy - 11, sz.x + 18, 22);
        theme::fillRoundRect(dc, r, 11, bg);
        dc.SetTextForeground(fg);
        dc.DrawText(s, x + 9, cy - sz.y / 2);
        if (outW) *outW = r.width;
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        DoPrepareDC(dc);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.appBg));
        dc.Clear();
        auto sz = GetClientSize();
        int left = theme::kPadLarge, right = std::max(sz.x - theme::kPadLarge, 700);
        int top = theme::kPadLarge;
        switch (view_->GetStage()) {
            case ImportView::Stage::Empty: {
                dropRect_ = wxRect(left, top, right - left, 260);
                theme::fillRoundRect(dc, dropRect_, 10, c.surface, c.borderStrong);
                dc.SetPen(wxPen(c.borderStrong, 1, wxPENSTYLE_SHORT_DASH));
                dc.SetBrush(*wxTRANSPARENT_BRUSH);
                dc.DrawRoundedRectangle(dropRect_.Deflate(10), 8);
                dc.SetFont(theme::font(Font::Big));
                dc.SetTextForeground(c.text);
                wxString t1 = "Drop a bank file here";
                auto s1 = dc.GetTextExtent(t1);
                dc.DrawText(t1, dropRect_.x + (dropRect_.width - s1.x) / 2, dropRect_.y + 80);
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.textMuted);
                wxString t2 = "OFX / QFX statements are matched against your register; QIF files import whole books. Or click to choose a file.";
                auto s2 = dc.GetTextExtent(t2);
                dc.DrawText(t2, dropRect_.x + (dropRect_.width - s2.x) / 2, dropRect_.y + 124);
                break;
            }
            case ImportView::Stage::PreviewQif:
            case ImportView::Stage::Done: {
                wxRect card(left, top, right - left, 120);
                theme::fillRoundRect(dc, card, 8, c.surface, c.border);
                bool done = view_->GetStage() == ImportView::Stage::Done;
                theme::fillRoundRect(dc, wxRect(card.x + 24, card.y + 30, 60, 60), 30, done ? c.positiveSoft : c.accentSoft);
                dc.SetFont(theme::font(Font::Big));
                dc.SetTextForeground(done ? c.positive : c.accent);
                wxString glyph = done ? wxString(L"\x2713") : wxString(L"\x2193");
                auto gs = dc.GetTextExtent(glyph);
                dc.DrawText(glyph, card.x + 54 - gs.x / 2, card.y + 60 - gs.y / 2);
                dc.SetFont(theme::font(Font::Title));
                dc.SetTextForeground(c.text);
                dc.DrawText(done ? "Import complete" : "Ready to import QIF", card.x + 104, card.y + 32);
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(view_->ResultText(), card.x + 104, card.y + 64);
                break;
            }
            case ImportView::Stage::PreviewOfx: {
                auto* plan = view_->Plan();
                if (!plan) break;
                // summary chips
                wxRect sum(left, top, right - left, kSummaryH);
                theme::fillRoundRect(dc, sum, 8, c.surface, c.border);
                int x = sum.x + 20, cy = sum.y + kSummaryH / 2;
                dc.SetFont(theme::font(Font::BodyBold));
                dc.SetTextForeground(c.text);
                wxString period = theme::date(plan->stmt.start) + wxString(L" \x2013 ") + theme::date(plan->stmt.end);
                dc.DrawText(wxString::Format("%d items", (int)plan->items.size()), x, cy - 20);
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(period, x, cy + 2);
                x += 170;
                int w;
                Chip(dc, x, cy, wxString::Format("%d matched", plan->count(tf::OfxAction::Match)), c.positiveSoft, c.positive, &w);
                x += w + 8;
                Chip(dc, x, cy, wxString::Format("%d new", plan->count(tf::OfxAction::New)), c.accentSoft, c.accent, &w);
                x += w + 8;
                Chip(dc, x, cy, wxString::Format("%d already imported", plan->count(tf::OfxAction::Duplicate)), c.surfaceAlt, c.textMuted, &w);
                if (plan->stmt.ledgerBalance) {
                    dc.SetFont(theme::font(Font::Small));
                    dc.SetTextForeground(c.textMuted);
                    theme::drawTextRight(dc, "Statement ending balance", sum.GetRight() - 20, cy - 20);
                    dc.SetFont(theme::font(Font::BodyBold));
                    dc.SetTextForeground(c.text);
                    theme::drawTextRight(dc, theme::money(*plan->stmt.ledgerBalance, true), sum.GetRight() - 20, cy);
                }
                // table
                int ty = top + kSummaryH + 16;
                int n = static_cast<int>(plan->items.size());
                wxRect card(left, ty, right - left, 36 + n * kRowH);
                theme::fillRoundRect(dc, card, 8, c.surface, c.border);
                int cStatus = left + 16, cDate = left + 140, cBank = left + 250, cPayee = cBank + (right - left - 520) * 45 / 100;
                int cCat = cPayee + (right - left - 520) * 30 / 100, cAmt = right - 20;
                dc.SetFont(theme::font(Font::SmallBold));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText("STATUS", cStatus, ty + 11);
                dc.DrawText("DATE", cDate, ty + 11);
                dc.DrawText("BANK DESCRIPTION", cBank, ty + 11);
                dc.DrawText("PAYEE", cPayee, ty + 11);
                dc.DrawText("CATEGORY / MATCH", cCat, ty + 11);
                theme::drawTextRight(dc, "AMOUNT", cAmt, ty + 11);
                dc.SetPen(wxPen(c.border));
                dc.DrawLine(card.x, ty + 35, card.GetRight(), ty + 35);
                for (int i = 0; i < n; ++i) {
                    auto& it = plan->items[i];
                    int y = ty + 36 + i * kRowH;
                    if (i > 0) {
                        dc.SetPen(wxPen(theme::blend(c.border, c.surface, 0.35)));
                        dc.DrawLine(card.x + 1, y, card.GetRight() - 1, y);
                    }
                    int rcy = y + kRowH / 2, rty = y + 7;
                    switch (it.action) {
                        case tf::OfxAction::Match: Chip(dc, cStatus, rcy, "Matched", c.positiveSoft, c.positive); break;
                        case tf::OfxAction::New: Chip(dc, cStatus, rcy, "New", c.accentSoft, c.accent); break;
                        case tf::OfxAction::Duplicate: Chip(dc, cStatus, rcy, "Duplicate", c.surfaceAlt, c.textMuted); break;
                    }
                    dc.SetFont(theme::font(Font::Body));
                    dc.SetTextForeground(c.textMuted);
                    dc.DrawText(theme::date(it.src.user.valid() ? it.src.user : it.src.posted), cDate, rty);
                    theme::drawTextEllipsized(dc, theme::u8(it.src.name), cBank, rty, cPayee - cBank - 12);
                    wxString payee, cat;
                    if (it.action == tf::OfxAction::New) {
                        payee = theme::u8(it.payee);
                        auto a = ctx_.ledger->account(it.counterAccountId);
                        cat = a ? theme::u8(a->fullName).AfterFirst(':') : wxString("Uncategorized");
                    } else if (it.matchedTxnId || it.matchedSplitId) {
                        tf::Id tid = it.matchedTxnId;
                        if (!tid) {
                            auto q = ctx_.ledger->db().prepare("SELECT txn_id FROM splits WHERE id=?");
                            q.bind(1, it.matchedSplitId);
                            if (q.step()) tid = q.i64(0);
                        }
                        if (auto t = ctx_.ledger->transaction(tid)) {
                            payee = theme::u8(t->payee);
                            cat = (it.action == tf::OfxAction::Match ? "Register " : "Imported ") + theme::date(t->date) +
                                  (t->num.empty() ? wxString() : "  #" + theme::u8(t->num));
                        }
                    }
                    dc.SetTextForeground(c.text);
                    theme::drawTextEllipsized(dc, payee, cPayee, rty, cCat - cPayee - 12);
                    dc.SetTextForeground(it.action == tf::OfxAction::New ? c.text : c.textMuted);
                    theme::drawTextEllipsized(dc, cat, cCat, rty, cAmt - 120 - cCat);
                    dc.SetFont(theme::font(Font::Numeric));
                    dc.SetTextForeground(it.src.amount.cents > 0 ? c.positive : c.text);
                    theme::drawTextRight(dc, theme::money(it.src.amount), cAmt, rty);
                }
                break;
            }
        }
    }

    ImportView* view_;
    AppContext& ctx_;
    wxRect dropRect_;
};

class ImportDropTarget : public wxFileDropTarget {
public:
    explicit ImportDropTarget(ImportView* v) : view_(v) {}
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString& files) override {
        return !files.empty() && view_->LoadFile(files[0]);
    }

private:
    ImportView* view_;
};

ImportView::ImportView(wxWindow* parent, AppContext& ctx) : ViewBase(parent, ctx) {
    auto* s = new wxBoxSizer(wxVERTICAL);
    header_ = new HeaderBar(this, "Import");
    account_ = new wxChoice(header_, wxID_ANY, wxDefaultPosition, wxSize(220, -1));
    account_->SetFont(theme::font(Font::Body));
    account_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { Replan(); });
    choose_ = new FlatButton(header_, "Choose file...", ButtonStyle::Secondary);
    choose_->onClick = [this] { ChooseFile(); };
    import_ = new FlatButton(header_, "Import", ButtonStyle::Primary);
    import_->onClick = [this] { DoImport(); };
    reconcile_ = new FlatButton(header_, "Reconcile now", ButtonStyle::Primary);
    reconcile_->onClick = [this] { ctx_.navigate(NavRequest{ViewId::Reconcile, lastAccount_}); };
    header_->Right()->Add(account_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    header_->Right()->Add(choose_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    header_->Right()->Add(import_, 0, wxALIGN_CENTER_VERTICAL);
    header_->Right()->Add(reconcile_, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(header_, 0, wxEXPAND);
    canvas_ = new ImportCanvas(this, this, ctx);
    s->Add(canvas_, 1, wxEXPAND);
    SetSizer(s);
    SetDropTarget(new ImportDropTarget(this));
    UpdateChrome();
}

void ImportView::Reload() {
    FillAccountChoice();
    if (stage_ == Stage::PreviewOfx) Replan();
    UpdateChrome();
}

void ImportView::FillAccountChoice() {
    tf::Id sel = plan_ ? plan_->accountId : tf::kNoId;
    account_->Clear();
    choiceIds_.clear();
    for (auto& a : ctx_.ledger->accounts()) {
        if (a.placeholder || a.hidden) continue;
        if (a.type != tf::AccountType::Asset && a.type != tf::AccountType::Liability) continue;
        account_->Append(theme::u8(a.name));
        choiceIds_.push_back(a.id);
        if (a.id == sel) account_->SetSelection(static_cast<int>(choiceIds_.size()) - 1);
    }
}

void ImportView::ChooseFile() {
    wxFileDialog dlg(this, "Import", ctx_.dataDir, "", "Statements and QIF (*.ofx;*.qfx;*.qif)|*.ofx;*.qfx;*.qif|All files (*.*)|*.*",
                     wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() == wxID_OK) LoadFile(dlg.GetPath());
}

bool ImportView::LoadFile(const wxString& path) {
    path_ = path;
    plan_.reset();
    stmts_.clear();
    wxString ext = wxFileName(path).GetExt().Lower();
    try {
        if (ext == "qif") {
            stage_ = Stage::PreviewQif;
            result_ = wxFileName(path).GetFullName() + ": accounts, categories and transfers will be created; this can be undone.";
        } else {
            stmts_ = tf::parseOfxFile(theme::s8(path));
            auto& st = stmts_.front();
            auto mapped = tf::findAccountForStatement(*ctx_.ledger, st);
            tf::Id acct = mapped ? *mapped : tf::kNoId;
            if (acct == tf::kNoId) {
                for (auto& a : ctx_.ledger->accounts())
                    if (a.kind == (st.creditCard ? tf::AccountKind::CreditCard : tf::AccountKind::Bank)) { acct = a.id; break; }
            }
            if (acct == tf::kNoId) {
                wxMessageBox("Create an account first (or import a QIF).", "Import", wxICON_INFORMATION, this);
                stage_ = Stage::Empty;
                UpdateChrome();
                return false;
            }
            plan_ = std::make_unique<tf::OfxPlan>(tf::planOfxImport(*ctx_.ledger, acct, st));
            stage_ = Stage::PreviewOfx;
        }
    } catch (const std::exception& e) {
        wxMessageBox(theme::u8(e.what()), "Import failed", wxICON_ERROR, this);
        stage_ = Stage::Empty;
    }
    FillAccountChoice();
    UpdateChrome();
    return stage_ != Stage::Empty;
}

void ImportView::Replan() {
    if (stmts_.empty() || !plan_) return;
    int sel = account_->GetSelection();
    tf::Id acct = sel >= 0 && sel < static_cast<int>(choiceIds_.size()) ? choiceIds_[sel] : plan_->accountId;
    plan_ = std::make_unique<tf::OfxPlan>(tf::planOfxImport(*ctx_.ledger, acct, stmts_.front()));
    UpdateChrome();
}

void ImportView::DoImport() {
    if (stage_ == Stage::PreviewOfx && plan_) {
        tf::OfxPlan plan = *plan_;
        tf::OfxApplyResult res;
        ctx_.run(tf::makeSnapshot("Import " + theme::s8(wxFileName(path_).GetFullName()),
                                  [&](tf::Ledger& l) { res = tf::applyOfxImport(l, plan); }));
        lastAccount_ = plan.accountId;
        auto a = ctx_.ledger->account(lastAccount_);
        result_ = wxString::Format("%d added, %d matched to existing, %d duplicates skipped into ", res.added, res.matched, res.duplicates) +
                  (a ? theme::u8(a->name) : wxString()) + ". Next: reconcile against the statement balance.";
        stage_ = Stage::Done;
        plan_.reset();
    } else if (stage_ == Stage::PreviewQif) {
        tf::QifImportResult res;
        std::string p = theme::s8(path_);
        ctx_.run(tf::makeSnapshot("Import QIF", [&](tf::Ledger& l) { res = tf::importQifFile(l, p); }));
        result_ = wxString::Format("%d transactions created (%d transfers paired), %d accounts, %d categories.", res.transactionsCreated,
                                   res.transfersPaired, res.accountsCreated, res.categoriesCreated);
        lastAccount_ = tf::kNoId;
        stage_ = Stage::Done;
    }
    UpdateChrome();
}

void ImportView::UpdateChrome() {
    bool ofx = stage_ == Stage::PreviewOfx;
    account_->Show(ofx);
    import_->Show(ofx || stage_ == Stage::PreviewQif);
    reconcile_->Show(stage_ == Stage::Done && lastAccount_ != tf::kNoId);
    choose_->SetLabelText(stage_ == Stage::Empty ? "Choose file..." : "Choose another...");
    if (ofx && plan_) {
        int n = plan_->count(tf::OfxAction::Match) + plan_->count(tf::OfxAction::New);
        import_->SetLabelText(wxString::Format("Import %d", n));
        header_->SetTitle("Import " + wxFileName(path_).GetFullName());
        header_->SetSubtitle("Bank account " + theme::u8(plan_->stmt.acctId) + "  " + wxString::FromUTF8("\xE2\x86\x92") + "  choose the register on the right");
    } else if (stage_ == Stage::PreviewQif) {
        import_->SetLabelText("Import");
        header_->SetTitle("Import " + wxFileName(path_).GetFullName());
        header_->SetSubtitle("Quicken Interchange Format");
    } else if (stage_ == Stage::Done) {
        header_->SetTitle("Import complete");
        header_->SetSubtitle(wxFileName(path_).GetFullName());
    } else {
        header_->SetTitle("Import");
        header_->SetSubtitle("OFX, QFX or QIF");
    }
    header_->Layout();
    canvas_->Update();
}

bool ImportView::ApplyState(const wxString& state) {
    if (state == "empty") {
        stage_ = Stage::Empty;
        plan_.reset();
        UpdateChrome();
        return true;
    }
    wxString sample = wxFileName(ctx_.dataDir, "checking_sep.ofx").GetFullPath();
    if (state.empty() || state == "default" || state == "preview") return LoadFile(sample);
    if (state == "done") return LoadFile(sample) && (DoImport(), true);
    return false;
}
