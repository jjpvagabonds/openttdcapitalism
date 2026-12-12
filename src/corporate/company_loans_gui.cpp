/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file company_loans_gui.cpp The loans window of the local company: offers and requests received (first,
 * with when they lapse) and made, loans as lender and as borrower, and for the selected one what it means
 * — its cost against the banks, the security, what a default would cost, the payments — with the orders:
 * make an offer or a request, accept, decline, withdraw, repay early. Loans between companies are private
 * dealings: the window shows the local company's own. Everything comes from GetLoanOffers(),
 * GetCompanyLoans(), EvaluateCompanyLoan() and PreviewCompanyLoanAction().
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "banking_gui.h"
#include "company_loan_balance.h"
#include "corporate_gui.h"
#include "debt_cmd.h"
#include "deal_gui.h"

#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../core/geometry_func.hpp"
#include "../strings_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"

#include "../widgets/deal_widget.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** Width the loans window's paragraphs are laid out for, in pixels at 1x zoom. */
static constexpr int LOANS_TEXT_WIDTH = 560;
/** No invalidation waiting to be applied. */
static constexpr int LOANS_NOTHING_PENDING = -1;
/** Rows of each list the window has room for at least, so it does not jump when an offer arrives. */
static constexpr size_t LOANS_MIN_ROWS = 3;

/**
 * Describe the security of a loan.
 * @param security The pledged asset; AssetKind::End for none.
 * @return E.g. "1,000 shares of Bart Transport", or "none".
 */
std::string GetLoanSecurityText(const AssetRef &security)
{
	if (!security.IsValid()) return GetString(STR_COMPANY_LOANS_SECURITY_NONE);
	return GetString(STR_COMPANY_LOANS_SECURITY_SHARES, security.quantity, GetCorporateCompanyName(security.issuer));
}

/**
 * Add what a loan on given terms means to the viewer: its interest, the banks it competes with, the
 * security and what a default would cost either party.
 * @param figures The figures to add to.
 * @param viewer The viewer: the lender or the borrower.
 * @param lender The lender.
 * @param borrower The borrower.
 * @param terms The terms (for a running loan, the principal is what is owed).
 */
void AddCompanyLoanEvaluation(CorporateFigures &figures, CompanyID viewer, CompanyID lender, CompanyID borrower, const CompanyLoanTerms &terms)
{
	const CompanyLoanEvaluation e = EvaluateCompanyLoan(viewer, lender, borrower, terms);
	auto add = [&figures](StringID label, std::string value, TextColour colour = TC_WHITE) { figures.push_back({GetString(label), std::move(value), colour}); };
	add(e.viewer_lends ? STR_COMPANY_LOANS_EARN_MONTH : STR_COMPANY_LOANS_COST_MONTH, GetCorporateMoneyString(e.monthly_interest));
	add(e.viewer_lends ? STR_COMPANY_LOANS_EARN_TERM : STR_COMPANY_LOANS_COST_TERM, GetString(STR_COMPANY_LOANS_OVER_TERM, e.interest_over_term, GetCorporateMonthsString(terms.term_months)));
	if (!e.viewer_lends) {
		if (e.best_bank != Lender::End) {
			add(STR_COMPANY_LOANS_BEST_BANK, GetString(STR_COMPANY_LOANS_BEST_BANK_VALUE, GetLenderNameString(e.best_bank), GetCorporatePercentString(e.best_bank_rate), e.best_bank_monthly_interest),
					e.best_bank_rate < terms.rate ? TC_ORANGE : TC_GREEN);
		} else {
			add(STR_COMPANY_LOANS_BEST_BANK, GetString(STR_COMPANY_LOANS_NO_BANK, e.banks_available), TC_GREEN);
		}
	}
	if (terms.security.IsValid()) {
		add(STR_COMPANY_LOANS_SECURITY, GetString(STR_COMPANY_LOANS_SECURITY_VALUE, GetLoanSecurityText(terms.security), e.security_value, GetCorporatePercentString(e.security_stake)));
	} else {
		add(STR_COMPANY_LOANS_SECURITY, GetString(STR_COMPANY_LOANS_SECURITY_NONE));
	}
	if (e.viewer_lends) {
		add(STR_COMPANY_LOANS_BORROWER_GRADE, GetString(STR_COMPANY_LOANS_BORROWER_GRADE_VALUE, GetCorporateGradeString(e.borrower_grade), GetCorporatePercentString(e.recovery_rate)), GetCorporateGradeColour(e.borrower_grade));
		add(STR_COMPANY_LOANS_IF_DEFAULT_LENDER, GetString(STR_COMPANY_LOANS_IF_DEFAULT_LENDER_VALUE, e.recovery, e.at_risk), e.at_risk > 0 ? TC_ORANGE : TC_WHITE);
	} else if (terms.security.IsValid()) {
		add(STR_COMPANY_LOANS_IF_DEFAULT_BORROWER, terms.keep_collateral ? GetString(STR_COMPANY_LOANS_IF_DEFAULT_KEEP, GetCorporateCompanyName(lender)) : GetString(STR_COMPANY_LOANS_IF_DEFAULT_AUCTION, e.collateral_recovery), TC_ORANGE);
	} else {
		add(STR_COMPANY_LOANS_IF_DEFAULT_BORROWER, GetString(STR_COMPANY_LOANS_IF_DEFAULT_UNSECURED), TC_ORANGE);
	}
}

/** The loans window of the local company; window number 0. */
struct CompanyLoansWindow : Window {
	CompanyID viewer = CompanyID::Invalid(); ///< The local company the data was queried for.
	std::vector<LoanOfferInfo> offer_infos{}; ///< Offers and requests made and received, those awaiting the viewer's answer first.
	std::vector<CompanyLoanInfo> loan_infos{}; ///< Loans as lender and as borrower.
	CorporateTable offers{}; ///< The table of #offer_infos.
	CorporateTable loans{}; ///< The table of #loan_infos.
	std::string alert{}; ///< Offers awaiting the viewer's answer.
	TextColour alert_colour = TC_BLACK; ///< Orange while an answer is awaited.
	CorporatePanel details{}; ///< What the selected offer or loan means.
	std::string footer{}; ///< The rules in a few words.
	uint32_t selected_offer = 0; ///< The selected offer; zero for none.
	uint32_t selected_loan = 0; ///< The selected loan; zero for none.
	std::string offer_refusal{}; ///< Why the viewer may not offer a loan now.
	std::string request_refusal{}; ///< Why it may not ask for one now.
	std::string accept_refusal{}; ///< Why it may not accept the selected offer.
	std::string decline_refusal{}; ///< Why it may not decline it.
	std::string withdraw_refusal{}; ///< Why it may not withdraw it.
	std::string repay_refusal{}; ///< Why it may not repay the selected loan.
	int pending = LOANS_NOTHING_PENDING; ///< The most thorough invalidation not yet applied (#CorporateInvalidation).
	std::map<WidgetID, Dimension> laid_out{}; ///< The size each content widget asked for at the last layout.

	/**
	 * Create the window.
	 * @param desc The window description.
	 * @param number The window number, 0.
	 * @param select The offer or loan to select first; zero for the first offer awaiting an answer.
	 */
	CompanyLoansWindow(WindowDesc &desc, WindowNumber number, uint32_t select) : Window(desc)
	{
		this->selected_offer = select;
		this->Refresh();
		this->CreateNestedTree();
		this->GetWidget<NWidgetStacked>(WID_CL_SEL_ACTIONS)->SetDisplayedPlane(Company::IsValidID(this->viewer) ? 0 : SZSP_NONE);
		this->FinishInitNested(number);
		this->UpdateButtons();
	}

	/**
	 * Select an offer (or, failing that, a loan of the same number) from outside: a news item clicked.
	 * @param select The offer or loan.
	 */
	void Select(uint32_t select)
	{
		this->selected_offer = select;
		this->selected_loan = 0;
		this->InvalidateData();
	}

	/**
	 * Find the selected offer.
	 * @return The offer, or nullptr.
	 */
	const LoanOfferInfo *GetSelectedOffer() const
	{
		for (const LoanOfferInfo &info : this->offer_infos) {
			if (info.id == this->selected_offer) return &info;
		}
		return nullptr;
	}

	/**
	 * Find the selected loan.
	 * @return The loan, or nullptr.
	 */
	const CompanyLoanInfo *GetSelectedLoan() const
	{
		for (const CompanyLoanInfo &info : this->loan_infos) {
			if (info.loan.id == this->selected_loan) return &info;
		}
		return nullptr;
	}

	/** Query everything the window shows. */
	void Refresh()
	{
		this->viewer = _local_company;
		this->offer_infos.clear();
		this->loan_infos.clear();
		if (Company::IsValidID(this->viewer)) {
			this->offer_infos = GetLoanOffers(this->viewer);
			/* What awaits an answer first, the soonest to lapse first. */
			std::ranges::stable_sort(this->offer_infos, [this](const LoanOfferInfo &a, const LoanOfferInfo &b) {
				const bool a_waits = a.to == this->viewer;
				const bool b_waits = b.to == this->viewer;
				if (a_waits != b_waits) return a_waits;
				return a.expires < b.expires;
			});
			this->loan_infos = GetCompanyLoans(this->viewer);
		}
		/* Keep the selection while it exists; else the first offer awaiting an answer. */
		if (this->GetSelectedOffer() == nullptr) {
			const uint32_t wanted = this->selected_offer;
			this->selected_offer = 0;
			for (const CompanyLoanInfo &info : this->loan_infos) {
				if (wanted != 0 && info.loan.id == wanted && this->selected_loan == 0) this->selected_loan = wanted;
			}
		}
		if (this->GetSelectedLoan() == nullptr) this->selected_loan = 0;
		if (this->selected_offer == 0 && this->selected_loan == 0) {
			if (!this->offer_infos.empty()) {
				this->selected_offer = this->offer_infos.front().id;
			} else if (!this->loan_infos.empty()) {
				this->selected_loan = this->loan_infos.front().loan.id;
			}
		}
		this->BuildAlert();
		this->BuildOffers();
		this->BuildLoans();
		this->BuildDetails();
		this->BuildRefusals();
		this->footer = GetString(AreCompanyLoansEnabled() ? STR_COMPANY_LOANS_FOOTER : STR_COMPANY_LOANS_FOOTER_OFF, GetCorporatePercentString(COMPANY_LOAN_MAX_MARGIN),
				GetCorporateMonthsString(COMPANY_LOAN_MIN_TERM_MONTHS), GetCorporateMonthsString(COMPANY_LOAN_MAX_TERM_MONTHS), COMPANY_LOAN_OFFER_DAYS);
	}

	/** Build the alert: how many offers await the viewer's answer, and when the first lapses. */
	void BuildAlert()
	{
		this->alert_colour = TC_BLACK;
		if (!Company::IsValidID(this->viewer)) {
			this->alert = GetString(STR_COMPANY_LOANS_SPECTATOR);
			return;
		}
		if (!IsBankingEnabled()) {
			this->alert = GetString(STR_COMPANY_LOANS_BANKING_OFF);
			return;
		}
		uint waiting = 0;
		const LoanOfferInfo *first = nullptr;
		for (const LoanOfferInfo &info : this->offer_infos) {
			if (info.to != this->viewer) continue;
			waiting++;
			if (first == nullptr) first = &info;
		}
		if (first == nullptr) {
			this->alert = GetString(STR_COMPANY_LOANS_NOTHING_WAITING);
			return;
		}
		this->alert = GetString(STR_COMPANY_LOANS_WAITING, waiting, GetCorporateCompanyName(first->from), GetCorporateDateString(first->expires));
		this->alert_colour = TC_ORANGE;
	}

	/**
	 * Get what an offer is, from the viewer's side.
	 * @param info The offer.
	 * @return E.g. "offers you a loan".
	 */
	StringID GetOfferKind(const LoanOfferInfo &info) const
	{
		const bool received = info.to == this->viewer;
		if (info.proposal.by_lender) return received ? STR_COMPANY_LOANS_KIND_OFFERS_YOU : STR_COMPANY_LOANS_KIND_YOUR_OFFER;
		return received ? STR_COMPANY_LOANS_KIND_ASKS_YOU : STR_COMPANY_LOANS_KIND_YOUR_REQUEST;
	}

	/** Build the table of offers and requests. */
	void BuildOffers()
	{
		this->offers = {};
		this->offers.headers = {GetString(STR_COMPANY_LOANS_COLUMN_OFFERS_WITH), GetString(STR_COMPANY_LOANS_COLUMN_WHAT), GetString(STR_COMPANY_LOANS_COLUMN_AMOUNT), GetString(STR_COMPANY_LOANS_COLUMN_RATE),
				GetString(STR_COMPANY_LOANS_COLUMN_TERM), GetString(STR_COMPANY_LOANS_COLUMN_SECURITY), GetString(STR_COMPANY_LOANS_COLUMN_LAPSES)};
		for (const LoanOfferInfo &info : this->offer_infos) {
			const bool received = info.to == this->viewer;
			const CompanyLoanTerms &t = info.proposal.terms;
			this->offers.AddRow({
				{GetCorporateCompanyName(received ? info.from : info.to), received ? TC_ORANGE : TC_GOLD},
				{GetString(this->GetOfferKind(info))},
				{GetCorporateMoneyString(t.principal)},
				{GetCorporatePercentString(t.rate)},
				{GetCorporateMonthsString(t.term_months)},
				{GetLoanSecurityText(t.security)},
				{GetCorporateDateString(info.expires), received ? TC_ORANGE : TC_WHITE},
			});
		}
	}

	/** Build the table of loans. */
	void BuildLoans()
	{
		this->loans = {};
		this->loans.headers = {GetString(STR_COMPANY_LOANS_COLUMN_LOANS_WITH), GetString(STR_COMPANY_LOANS_COLUMN_YOU), GetString(STR_COMPANY_LOANS_COLUMN_OWED), GetString(STR_COMPANY_LOANS_COLUMN_RATE),
				GetString(STR_COMPANY_LOANS_COLUMN_NEXT), GetString(STR_COMPANY_LOANS_COLUMN_MATURITY), GetString(STR_COMPANY_LOANS_COLUMN_SECURITY), GetString(STR_COMPANY_LOANS_COLUMN_STATUS)};
		const std::string next = GetCorporateDateString(GetBankMonthStart(1));
		for (const CompanyLoanInfo &info : this->loan_infos) {
			const CompanyLoan &l = info.loan;
			const bool lent = l.lender == this->viewer;
			AssetRef security{};
			for (uint32_t id : info.liens) {
				for (const LienInfo &lien : GetLiensOnDebt({DebtKind::CompanyLoan, l.borrower, Lender::End, l.id})) {
					if (lien.lien.id == id) security = lien.lien.asset;
				}
			}
			std::string status = GetString(STR_COMPANY_LOANS_STATUS_CURRENT);
			TextColour colour = TC_WHITE;
			if (info.in_default) {
				status = GetString(STR_COMPANY_LOANS_STATUS_DEFAULT);
				colour = TC_RED;
			} else if (l.arrears > 0) {
				status = GetString(STR_COMPANY_LOANS_STATUS_OVERDUE, l.arrears);
				colour = TC_ORANGE;
			}
			const std::string with = lent ? GetCorporateCompanyName(l.borrower) : (l.IsHeldByPublic() ? GetString(STR_COMPANY_LOANS_PUBLIC) : GetCorporateCompanyName(l.lender));
			this->loans.AddRow({
				{with, TC_GOLD},
				{GetString(lent ? STR_COMPANY_LOANS_YOU_LENT : STR_COMPANY_LOANS_YOU_BORROWED)},
				{GetCorporateMoneyString(l.principal)},
				{GetCorporatePercentString(l.rate)},
				{GetString(STR_BANKING_DATED_AMOUNT, info.monthly_interest, next)},
				{GetCorporateDateString(l.maturity)},
				{GetLoanSecurityText(security)},
				{status, colour},
			});
		}
	}

	/** Build what the selected offer or loan means to the viewer. */
	void BuildDetails()
	{
		this->details.blocks.clear();
		if (const LoanOfferInfo *info = this->GetSelectedOffer(); info != nullptr) {
			const CompanyLoanTerms &t = info->proposal.terms;
			const CompanyID lender = info->proposal.by_lender ? info->from : info->to;
			const CompanyID borrower = info->proposal.by_lender ? info->to : info->from;
			const bool received = info->to == this->viewer;
			const StringID sentence = received ? (info->proposal.by_lender ? STR_COMPANY_LOANS_DETAIL_OFFERED : STR_COMPANY_LOANS_DETAIL_REQUESTED)
					: (info->proposal.by_lender ? STR_COMPANY_LOANS_DETAIL_YOUR_OFFER : STR_COMPANY_LOANS_DETAIL_YOUR_REQUEST);
			this->details.AddText(GetString(sentence, GetCorporateCompanyName(received ? info->from : info->to), t.principal, GetCorporatePercentString(t.rate), GetCorporateMonthsString(t.term_months),
					GetCorporateDateString(info->expires)), received ? TC_ORANGE : TC_BLACK);
			CorporateFigures figures;
			AddCompanyLoanEvaluation(figures, this->viewer, lender, borrower, t);
			this->details.AddFigures(std::move(figures));
			if (received && info->accept_refusal != DebtRefusal::None) this->details.AddText(GetString(STR_COMPANY_LOANS_CANNOT_ACCEPT, GetDebtRefusalReason(info->accept_refusal)), TC_RED);
			return;
		}
		if (const CompanyLoanInfo *info = this->GetSelectedLoan(); info != nullptr) {
			const CompanyLoan &l = info->loan;
			const bool lent = l.lender == this->viewer;
			CorporateFigures figures;
			auto add = [&figures](StringID label, std::string value, TextColour colour = TC_WHITE) { figures.push_back({GetString(label), std::move(value), colour}); };
			add(STR_COMPANY_LOANS_OWED, GetCorporateMoneyString(l.principal));
			add(STR_COMPANY_LOANS_OVERDUE, GetCorporateMoneyString(l.arrears), l.arrears > 0 ? TC_RED : TC_WHITE);
			add(lent ? STR_COMPANY_LOANS_EARN_MONTH : STR_COMPANY_LOANS_COST_MONTH, GetCorporateMoneyString(info->monthly_interest));
			add(STR_COMPANY_LOANS_MATURITY, GetString(STR_BANKING_DATED_AMOUNT, l.principal, GetCorporateDateString(l.maturity)));
			add(STR_COMPANY_LOANS_COLLATERAL, info->liens.empty() ? GetString(STR_COMPANY_LOANS_SECURITY_NONE) : GetString(STR_COMPANY_LOANS_COLLATERAL_VALUE, info->collateral_value,
					GetString(l.keep_collateral ? STR_COMPANY_LOANS_KEPT_ON_DEFAULT : STR_COMPANY_LOANS_AUCTIONED_ON_DEFAULT)));
			add(STR_COMPANY_LOANS_WORTH, GetCorporateMoneyString(info->value_to_lender));
			this->details.AddText(GetString(lent ? STR_COMPANY_LOANS_DETAIL_LENT : STR_COMPANY_LOANS_DETAIL_BORROWED, lent ? GetCorporateCompanyName(l.borrower) : GetCorporateCompanyName(l.lender),
					GetCorporatePercentString(l.rate), GetCorporateDateString(l.start)));
			this->details.AddFigures(std::move(figures));
			if (info->in_default) this->details.AddText(GetString(lent ? STR_COMPANY_LOANS_DEFAULT_LENDER : STR_COMPANY_LOANS_DEFAULT_BORROWER), TC_RED);
			return;
		}
		/* A spectator was told above (the alert) that it has no loans. */
		if (Company::IsValidID(this->viewer)) this->details.AddText(GetString(STR_COMPANY_LOANS_SELECT));
	}

	/** Find out which orders are possible now, and why not. */
	void BuildRefusals()
	{
		auto reason = [](DebtRefusal refusal) { return refusal == DebtRefusal::None ? std::string{} : GetDebtRefusalReason(refusal); };
		this->offer_refusal = this->request_refusal = this->accept_refusal = this->decline_refusal = this->withdraw_refusal = this->repay_refusal = {};
		if (!Company::IsValidID(this->viewer)) return;
		/* Making an offer or a request: possible when some other company may be the counterparty (the dialog
		 * lets the player choose it and says why another is refused); else the first company's refusal. */
		std::optional<DebtRefusal> offer_refusal;
		std::optional<DebtRefusal> request_refusal;
		for (const Company *c : Company::Iterate()) {
			if (c->index == this->viewer) continue;
			const DebtRefusal offer = GetCompanyLoanTermsOnOffer(this->viewer, CompanyLoanAction::Offer, c->index).refusal;
			const DebtRefusal request = GetCompanyLoanTermsOnOffer(this->viewer, CompanyLoanAction::Request, c->index).refusal;
			if (!offer_refusal.has_value() || offer == DebtRefusal::None) offer_refusal = offer;
			if (!request_refusal.has_value() || request == DebtRefusal::None) request_refusal = request;
		}
		if (!offer_refusal.has_value()) {
			this->offer_refusal = this->request_refusal = GetString(STR_COMPANY_LOANS_NO_OTHER_COMPANY);
		} else {
			this->offer_refusal = reason(*offer_refusal);
			this->request_refusal = reason(*request_refusal);
		}
		const LoanOfferInfo *offer = this->GetSelectedOffer();
		if (offer == nullptr) {
			this->accept_refusal = this->decline_refusal = this->withdraw_refusal = GetString(STR_COMPANY_LOANS_SELECT_OFFER);
		} else {
			this->accept_refusal = reason(offer->to == this->viewer ? offer->accept_refusal : DebtRefusal::NotAddressee);
			this->decline_refusal = reason(QuoteCompanyLoanAction(this->viewer, CompanyLoanAction::Decline, CompanyID::Invalid(), offer->id, {}, StockQueryBasis::LastValuation).refusal);
			this->withdraw_refusal = reason(QuoteCompanyLoanAction(this->viewer, CompanyLoanAction::Withdraw, CompanyID::Invalid(), offer->id, {}, StockQueryBasis::LastValuation).refusal);
		}
		const CompanyLoanInfo *loan = this->GetSelectedLoan();
		this->repay_refusal = loan == nullptr ? GetString(STR_COMPANY_LOANS_SELECT_LOAN) : reason(GetCompanyLoanRepaymentRange(this->viewer, loan->loan.id).refusal);
	}

	/** Enable the orders that are possible now. */
	void UpdateButtons()
	{
		this->SetWidgetDisabledState(WID_CL_OFFER, !this->offer_refusal.empty());
		this->SetWidgetDisabledState(WID_CL_REQUEST, !this->request_refusal.empty());
		this->SetWidgetDisabledState(WID_CL_ACCEPT, !this->accept_refusal.empty());
		this->SetWidgetDisabledState(WID_CL_DECLINE, !this->decline_refusal.empty());
		this->SetWidgetDisabledState(WID_CL_WITHDRAW, !this->withdraw_refusal.empty());
		this->SetWidgetDisabledState(WID_CL_REPAY, !this->repay_refusal.empty());
	}

	/**
	 * Get the row of the table of a list that is selected.
	 * @param offers True for the offers, false for the loans.
	 * @return The row, or -1.
	 */
	int GetSelectedRow(bool offers) const
	{
		if (offers) {
			for (size_t i = 0; i < this->offer_infos.size(); i++) {
				if (this->offer_infos[i].id == this->selected_offer) return static_cast<int>(i);
			}
			return -1;
		}
		for (size_t i = 0; i < this->loan_infos.size(); i++) {
			if (this->loan_infos[i].loan.id == this->selected_loan) return static_cast<int>(i);
		}
		return -1;
	}

	/**
	 * Get the size of a list: room for at least a few rows, so the window does not jump.
	 * @param table The table.
	 * @return The size.
	 */
	static Dimension GetListSize(const CorporateTable &table)
	{
		CorporateTable sample = table;
		while (sample.rows.size() < LOANS_MIN_ROWS) sample.AddRow({});
		return GetCorporateTableSize(sample);
	}

	/**
	 * Get the size a content widget needs for the data shown.
	 * @param widget The widget.
	 * @return The size; zero for widgets without content of their own.
	 */
	Dimension GetContentSize(WidgetID widget) const
	{
		const int width = ScaleGUITrad(LOANS_TEXT_WIDTH);
		switch (widget) {
			case WID_CL_ALERT: return {static_cast<uint>(width), static_cast<uint>(GetStringHeight(this->alert, width))};
			case WID_CL_OFFERS: return GetListSize(this->offers);
			case WID_CL_LOANS: return GetListSize(this->loans);
			case WID_CL_DETAILS: return GetCorporatePanelSize(this->details, width);
			case WID_CL_FOOTER: return {static_cast<uint>(width), static_cast<uint>(GetStringHeight(this->footer, width, FS_SMALL))};
			default: return {0, 0};
		}
	}

	void OnInit() override
	{
		this->laid_out.clear();
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		const Dimension needed = this->GetContentSize(widget);
		if (needed.width == 0 && needed.height == 0) return;
		this->laid_out[widget] = needed;
		size = maxdim(size, needed);
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_CL_ALERT: DrawStringMultiLine(r, this->alert, this->alert_colour); break;
			case WID_CL_OFFERS:
				DrawCorporateTable(r, this->offers, this->GetSelectedRow(true));
				if (this->offers.rows.empty()) DrawString(r.left, r.right, r.top + GetCorporateFigureLineHeight() + WidgetDimensions::scaled.vsep_normal, STR_COMPANY_LOANS_NO_OFFERS, TC_BLACK);
				break;
			case WID_CL_LOANS:
				DrawCorporateTable(r, this->loans, this->GetSelectedRow(false));
				if (this->loans.rows.empty()) DrawString(r.left, r.right, r.top + GetCorporateFigureLineHeight() + WidgetDimensions::scaled.vsep_normal, STR_COMPANY_LOANS_NO_LOANS, TC_BLACK);
				break;
			case WID_CL_DETAILS: DrawCorporatePanel(r, this->details); break;
			case WID_CL_FOOTER: DrawStringMultiLine(r, this->footer, TC_BLACK, SA_LEFT, false, FS_SMALL); break;
		}
	}

	/**
	 * Show a button's tooltip: what it does and, when it is disabled, why.
	 * @param description What the button does.
	 * @param refusal Why it is not possible now; empty when it is.
	 * @param close_cond When to close the tooltip.
	 */
	void ShowOrderTooltip(StringID description, const std::string &refusal, TooltipCloseCondition close_cond)
	{
		if (refusal.empty()) {
			GuiShowTooltips(this, GetEncodedString(STR_BANKING_TOOLTIP, GetString(description)), close_cond);
		} else {
			GuiShowTooltips(this, GetEncodedString(STR_BANKING_TOOLTIP_REFUSED, GetString(description), refusal), close_cond);
		}
	}

	bool OnTooltip([[maybe_unused]] Point pt, WidgetID widget, TooltipCloseCondition close_cond) override
	{
		switch (widget) {
			case WID_CL_OFFER: this->ShowOrderTooltip(STR_COMPANY_LOANS_OFFER_TOOLTIP, this->offer_refusal, close_cond); return true;
			case WID_CL_REQUEST: this->ShowOrderTooltip(STR_COMPANY_LOANS_REQUEST_TOOLTIP, this->request_refusal, close_cond); return true;
			case WID_CL_ACCEPT: this->ShowOrderTooltip(STR_COMPANY_LOANS_ACCEPT_TOOLTIP, this->accept_refusal, close_cond); return true;
			case WID_CL_DECLINE: this->ShowOrderTooltip(STR_COMPANY_LOANS_DECLINE_TOOLTIP, this->decline_refusal, close_cond); return true;
			case WID_CL_WITHDRAW: this->ShowOrderTooltip(STR_COMPANY_LOANS_WITHDRAW_TOOLTIP, this->withdraw_refusal, close_cond); return true;
			case WID_CL_REPAY: this->ShowOrderTooltip(STR_COMPANY_LOANS_REPAY_TOOLTIP, this->repay_refusal, close_cond); return true;
			default: return false;
		}
	}

	void OnClick(Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_CL_OFFERS: {
				const int row = GetCorporateTableRowAt(this->GetWidget<NWidgetBase>(widget)->GetCurrentRect(), this->offers, pt.y);
				if (row < 0) return;
				this->selected_offer = this->offer_infos[row].id;
				this->selected_loan = 0;
				this->InvalidateData();
				return;
			}
			case WID_CL_LOANS: {
				const int row = GetCorporateTableRowAt(this->GetWidget<NWidgetBase>(widget)->GetCurrentRect(), this->loans, pt.y);
				if (row < 0) return;
				this->selected_loan = this->loan_infos[row].loan.id;
				this->selected_offer = 0;
				this->InvalidateData();
				return;
			}
			default:
				break;
		}
		if (this->IsWidgetDisabled(widget)) return;
		switch (widget) {
			case WID_CL_OFFER: ShowCompanyLoanOrderWindow(this, CompanyLoanAction::Offer, 0, CompanyID::Invalid()); break;
			case WID_CL_REQUEST: ShowCompanyLoanOrderWindow(this, CompanyLoanAction::Request, 0, CompanyID::Invalid()); break;
			case WID_CL_ACCEPT: ShowCompanyLoanOrderWindow(this, CompanyLoanAction::Accept, this->selected_offer, CompanyID::Invalid()); break;
			case WID_CL_REPAY: ShowCompanyLoanOrderWindow(this, CompanyLoanAction::Repay, this->selected_loan, CompanyID::Invalid()); break;
			case WID_CL_DECLINE:
			case WID_CL_WITHDRAW:
				/* Saying no needs no terms: the command checks it is the addressee (or the proposer). */
				Command<CMD_COMPANY_LOAN>::Post(STR_ERROR_DEBT_ACTION_FAILED, widget == WID_CL_DECLINE ? CompanyLoanAction::Decline : CompanyLoanAction::Withdraw, CompanyID::Invalid(), this->selected_offer,
						Money{0}, BasisPoints{0}, uint16_t{0}, CompanyID::Invalid(), ShareCount{0}, false);
				break;
		}
	}

	/**
	 * Check whether the data outgrew the layout, or shrank so the window should shrink.
	 * @return True when the window must be laid out again.
	 */
	bool NeedsLayout() const
	{
		for (const auto &[widget, size] : this->laid_out) {
			const Dimension needed = this->GetContentSize(widget);
			if (needed.width > size.width || needed.height != size.height) return true;
		}
		return false;
	}

	void OnPaint() override
	{
		/* The local company changed, or the systems told of changes: query once. */
		if (this->viewer != _local_company || this->pending != LOANS_NOTHING_PENDING) {
			const bool viewer_changed = this->viewer != _local_company;
			this->pending = LOANS_NOTHING_PENDING;
			this->Refresh();
			if (viewer_changed || this->NeedsLayout()) {
				this->GetWidget<NWidgetStacked>(WID_CL_SEL_ACTIONS)->SetDisplayedPlane(Company::IsValidID(this->viewer) ? 0 : SZSP_NONE);
				this->UpdateButtons();
				this->ReInit();
				return;
			}
		}
		this->UpdateButtons();
		this->DrawWidgets();
	}

	/**
	 * Some data on this window has become invalid: an offer or a loan changed, or a day passed.
	 * @param data What changed (#CorporateInvalidation).
	 * @param gui_scope Whether the call is done from GUI scope.
	 */
	void OnInvalidateData(int data = 0, bool gui_scope = true) override
	{
		if (!gui_scope) return;
		this->pending = this->pending == LOANS_NOTHING_PENDING ? data : std::min(this->pending, data);
		this->SetDirty();
	}
};

/** The widgets of the loans window. */
static constexpr std::initializer_list<NWidgetPart> _nested_company_loans_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, COLOUR_GREY),
		NWidget(WWT_CAPTION, COLOUR_GREY), SetStringTip(STR_COMPANY_LOANS_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, COLOUR_GREY),
		NWidget(WWT_STICKYBOX, COLOUR_GREY),
	EndContainer(),
	NWidget(WWT_PANEL, COLOUR_GREY),
		NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.sparse), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CL_ALERT), SetFill(1, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CL_OFFERS), SetFill(1, 0), SetToolTip(STR_COMPANY_LOANS_OFFERS_TOOLTIP),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CL_LOANS), SetFill(1, 0), SetToolTip(STR_COMPANY_LOANS_LOANS_TOOLTIP),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CL_DETAILS), SetFill(1, 0),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_SELECTION, INVALID_COLOUR, WID_CL_SEL_ACTIONS),
		NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CL_OFFER), SetStringTip(STR_COMPANY_LOANS_OFFER), SetFill(1, 0),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CL_REQUEST), SetStringTip(STR_COMPANY_LOANS_REQUEST), SetFill(1, 0),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CL_ACCEPT), SetStringTip(STR_COMPANY_LOANS_ACCEPT), SetFill(1, 0),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CL_DECLINE), SetStringTip(STR_COMPANY_LOANS_DECLINE), SetFill(1, 0),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CL_WITHDRAW), SetStringTip(STR_COMPANY_LOANS_WITHDRAW), SetFill(1, 0),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CL_REPAY), SetStringTip(STR_COMPANY_LOANS_REPAY), SetFill(1, 0),
		EndContainer(),
	EndContainer(),
	NWidget(WWT_PANEL, COLOUR_GREY),
		NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CL_FOOTER), SetFill(1, 0), SetPadding(WidgetDimensions::unscaled.framerect),
	EndContainer(),
};

/** The description of the loans window. */
static WindowDesc _company_loans_desc(
	WDP_AUTO, "corporate_company_loans", 0, 0,
	WC_COMPANY_LOANS, WC_NONE,
	{},
	_nested_company_loans_widgets
);

/**
 * Open the local company's loans window, or bring it to the front.
 * @param select An offer or loan to select; zero for the first offer awaiting an answer.
 */
void ShowCompanyLoansWindow(uint32_t select)
{
	CompanyLoansWindow *w = AllocateWindowDescFront<CompanyLoansWindow>(_company_loans_desc, 0, select);
	if (w == nullptr && select != 0) {
		CompanyLoansWindow *open = dynamic_cast<CompanyLoansWindow *>(FindWindowById(WC_COMPANY_LOANS, 0));
		if (open != nullptr) open->Select(select);
	}
}
