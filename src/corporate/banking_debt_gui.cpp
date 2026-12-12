/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file banking_debt_gui.cpp The banking window's panels of debt: the three banks side by side (limit
 * and how it is arrived at, debt, rate and its build-up, covenants and their headroom, review and
 * notice), the bonds on offer and outstanding, and the maturity ladder. Everything comes from
 * GetBankFacilityTerms(), GetBankActionRange(), GetBondTermsOnOffer(), GetCompanyBonds() and
 * GetDebtMaturityLadder().
 */

#include "../stdafx.h"
#include "bank_calc.h"
#include "bank_func.h"
#include "banking_gui.h"
#include "credit_calc.h"
#include "credit_func.h"
#include "debt_func.h"

#include "../company_base.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Get a bank's covenant on the grade in words: the lowest grade and the grades to spare.
 * @param c The covenants.
 * @return The text.
 */
static std::string GetGradeCovenantText(const BankCovenantStatus &c)
{
	if (!c.applies || !IsValidCreditGrade(c.min_grade)) return GetCorporateNotApplicableString();
	if (c.grade_headroom < 0) return GetString(STR_BANKING_COVENANT_BROKEN, GetCorporateGradeString(c.min_grade));
	return GetString(STR_BANKING_COVENANT_GRADE, GetCorporateGradeString(c.min_grade), c.grade_headroom);
}

/**
 * Get a bank's covenant on the leverage in words: the highest leverage, today's and the net debt to spare.
 * @param c The covenants.
 * @return The text.
 */
static std::string GetLeverageCovenantText(const BankCovenantStatus &c)
{
	if (!c.applies || c.max_leverage <= 0) return GetCorporateNotApplicableString();
	return GetString(STR_BANKING_COVENANT_LEVERAGE, GetCorporatePercentString(BasisPoints{static_cast<int32_t>(c.max_leverage)}), GetCorporateShortMoneyString(c.debt_headroom));
}

/**
 * Get a bank's notice in words: an excess over a cut line or a called loan, with its date.
 * @param t The facility.
 * @return The text, or "-" without a notice.
 */
static std::string GetNoticeText(const BankFacilityTerms &t)
{
	if (t.called) return GetString(STR_BANKING_NOTICE_CALLED, GetCorporateShortMoneyString(t.due), GetCorporateDateString(t.due_date));
	if (t.due > 0) return GetString(STR_BANKING_NOTICE_DUE, GetCorporateShortMoneyString(t.due), GetCorporateDateString(t.due_date));
	return GetCorporateNotApplicableString();
}

/**
 * Build the panel of the banks: one column per bank, the rows of each limit's and each rate's build-up,
 * the debt, the covenants and the dates; each bank's character; why each order is not possible now.
 * @param view The view.
 */
void BuildBankPanel(BankingView &view)
{
	CorporateTable &table = view.banks;
	table = {};
	view.bank_notes.blocks.clear();
	table.headers.push_back({});
	std::array<BankFacilityTerms, LENDER_COUNT> terms{};
	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		const size_t i = to_underlying(lender);
		terms[i] = GetBankFacilityTerms(view.company, lender, StockQueryBasis::LastValuation);
		table.headers.push_back(GetString(GetLenderNameString(lender)));
		view.bank_characters[i] = GetString(STR_BANKING_BANK_NOTE, GetLenderNameString(lender), GetLenderCharacter(lender));
		for (BankAction action : {BankAction::Draw, BankAction::Repay}) {
			std::string &refusal = view.bank_refusals[i * 2 + to_underlying(action)];
			const BankRange range = GetBankActionRange(view.company, lender, action, StockQueryBasis::LastValuation);
			refusal = range.IsEmpty() ? GetBankRefusalReason(range.refusal, lender) : std::string{};
		}
	}

	const std::string na = GetCorporateNotApplicableString();
	/* A row: a label, then one cell per bank; asset-based rows are "-" at the Crown, which lends upstream's maximum loan. */
	auto row = [&](StringID label, auto cell, bool rule = false) {
		std::vector<CorporateCell> cells{{GetString(label), TC_GOLD}};
		for (const BankFacilityTerms &t : terms) cells.push_back(cell(t));
		table.AddRow(std::move(cells), rule);
	};
	auto asset_based = [](const BankFacilityTerms &t) { return GetLenderProfile(t.lender).basis == LenderLimitBasis::AssetValue; };
	auto money = [&](auto get) { return [&, get](const BankFacilityTerms &t) { return CorporateCell{asset_based(t) ? GetCorporateMoneyString(get(t)) : na}; }; };
	auto percent = [&](auto get) { return [&, get](const BankFacilityTerms &t) { return CorporateCell{asset_based(t) ? GetCorporatePercentString(get(t)) : na}; }; };

	row(STR_BANKING_BANK_LENDS_TO, [](const BankFacilityTerms &t) {
		const CreditGrade lowest = GetLenderMinimumGrade(t.lender);
		return CorporateCell{lowest == CreditGrade::D ? GetString(STR_BANKING_BANK_ANY_GRADE) : GetString(STR_BANKING_BANK_GRADE_OR_BETTER, GetCorporateGradeString(lowest))};
	});
	/* An outsider sees what each bank lends to whom, what the company owes it (coarsely), what is overdue and called (announced) and the rate (public: the base rate and the grade's spread). */
	const CompanyDisclosure &d = view.disclosure;
	if (!d.IsFull()) {
		row(STR_BANKING_BANK_DRAWN, [&d](const BankFacilityTerms &t) { return CorporateCell{GetCorporateFigureString(d, t.drawn)}; }, true);
		row(STR_BANKING_BANK_OVERDUE, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporateMoneyString(t.arrears), t.arrears > 0 ? TC_RED : TC_WHITE}; });
		row(STR_BANKING_BANK_RATE_NOW, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporatePercentString(t.rate_charged)}; });
		row(STR_BANKING_BANK_NOTICE, [](const BankFacilityTerms &t) { return CorporateCell{GetNoticeText(t), t.called || t.due > 0 ? TC_ORANGE : TC_WHITE}; });
		view.bank_notes.AddText(GetString(STR_BANKING_PRIVATE_NOTE, view.company, GetStockStakeThreshold(StakeLevel::Insider).base() / BASIS_POINTS_PER_PERCENT), TC_BLACK, FS_SMALL);
		return;
	}
	row(STR_BANKING_BANK_ASSET_VALUE, money([](const BankFacilityTerms &t) { return t.limit.asset_value; }), true);
	row(STR_BANKING_BANK_ADVANCE, percent([](const BankFacilityTerms &t) { return t.limit.advance; }));
	row(STR_BANKING_BANK_APPETITE, percent([](const BankFacilityTerms &t) { return t.limit.appetite_factor; }));
	row(STR_BANKING_BANK_GRADE_FACTOR, percent([](const BankFacilityTerms &t) { return t.limit.grade_factor; }));
	row(STR_BANKING_BANK_SECURED, money([](const BankFacilityTerms &t) { return t.limit.secured_extension; }));
	row(STR_BANKING_BANK_CEILING, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporateMoneyString(t.limit.ceiling)}; });
	row(STR_BANKING_BANK_OTHER_DEBT, money([](const BankFacilityTerms &t) { return t.limit.other_debt; }));
	row(STR_BANKING_BANK_LINE, [&](const BankFacilityTerms &t) { return CorporateCell{t.limit.line > 0 ? GetCorporateMoneyString(t.limit.line) : na}; });
	row(STR_BANKING_BANK_LIMIT, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporateMoneyString(t.limit.limit)}; });
	row(STR_BANKING_BANK_DRAWN, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporateMoneyString(t.drawn)}; }, true);
	row(STR_BANKING_BANK_OVERDUE, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporateMoneyString(t.arrears), t.arrears > 0 ? TC_RED : TC_WHITE}; });
	row(STR_BANKING_BANK_AVAILABLE, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporateMoneyString(t.available), t.draw_refusal != BankRefusal::None ? TC_ORANGE : TC_WHITE}; });
	row(STR_BANKING_BANK_BASE_RATE, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporatePercentString(t.rate_now.base)}; }, true);
	row(STR_BANKING_BANK_MARGIN, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporateChangeString(t.rate_now.margin)}; });
	row(STR_BANKING_BANK_SPREAD, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporateChangeString(t.rate_now.spread)}; });
	row(STR_BANKING_BANK_FLOOR, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporateChangeString(t.rate_now.floor)}; });
	row(STR_BANKING_BANK_RATE_NEXT, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporatePercentString(t.rate_now.total)}; });
	row(STR_BANKING_BANK_RATE_NOW, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporatePercentString(t.rate_charged)}; });
	row(STR_BANKING_BANK_INTEREST, [](const BankFacilityTerms &t) { return CorporateCell{GetCorporateMoneyString(t.monthly_interest)}; });
	/* Each covenant in red when it is the one broken: the grade's headroom is negative, the leverage's is gone. */
	row(STR_BANKING_BANK_COVENANT_GRADE, [](const BankFacilityTerms &t) { return CorporateCell{GetGradeCovenantText(t.covenants), t.covenants.applies && t.covenants.grade_headroom < 0 ? TC_RED : TC_WHITE}; }, true);
	row(STR_BANKING_BANK_COVENANT_LEVERAGE, [](const BankFacilityTerms &t) {
		const BankCovenantStatus &c = t.covenants;
		return CorporateCell{GetLeverageCovenantText(c), c.applies && c.max_leverage > 0 && c.leverage > c.max_leverage ? TC_RED : TC_WHITE};
	});
	row(STR_BANKING_BANK_REVIEW, [&](const BankFacilityTerms &t) { return CorporateCell{t.review_months > 0 ? GetCorporateDateString(t.review_date) : na}; });
	row(STR_BANKING_BANK_NOTICE, [](const BankFacilityTerms &t) { return CorporateCell{GetNoticeText(t), t.called || t.due > 0 ? TC_ORANGE : TC_WHITE}; });
}

/**
 * Build the panel of bonds: the terms on offer for each maturity and why they are (not) available,
 * and the bonds outstanding with their next coupon, maturity and redemption price.
 * @param view The view.
 */
void BuildBondPanel(BankingView &view)
{
	CorporatePanel &panel = view.bond_offers;
	panel.blocks.clear();
	const std::string na = GetCorporateNotApplicableString();

	if (!view.disclosure.IsFull()) {
		/* The bonds outstanding are public securities; what the company could issue now is its own business. */
		view.issue_refusals.fill(GetString(STR_BANKING_ONLY_OWNER, view.company));
		panel.AddText(GetString(STR_BANKING_BONDS_PUBLIC_NOTE, view.company));
	} else {
		CorporateTable offers;
		offers.headers = {GetString(STR_BANKING_BONDS_COLUMN_TERM), GetString(STR_BANKING_BONDS_COLUMN_BASE), GetString(STR_BANKING_BONDS_COLUMN_SPREAD), GetString(STR_BANKING_BONDS_COLUMN_PREMIUM),
				GetString(STR_BANKING_BONDS_COLUMN_COUPON), GetString(STR_BANKING_BONDS_COLUMN_LARGEST), GetString(STR_BANKING_BONDS_COLUMN_MATURITY)};
		const std::array<BondTermOffer, BOND_TERM_COUNT> terms = GetBondTermsOnOffer(view.company, StockQueryBasis::LastValuation);
		std::vector<std::string> reasons;
		for (size_t i = 0; i < terms.size(); i++) {
			const BondTermOffer &o = terms[i];
			const bool available = o.refusal == DebtRefusal::None;
			view.issue_refusals[i] = available ? std::string{} : GetDebtRefusalReason(o.refusal);
			if (!available && std::ranges::find(reasons, view.issue_refusals[i]) == reasons.end()) reasons.push_back(view.issue_refusals[i]);
			offers.AddRow({
				{GetString(STR_BANKING_BONDS_TERM, o.term_years), TC_GOLD},
				{GetCorporatePercentString(o.coupon.base)},
				{GetCorporateChangeString(o.coupon.spread)},
				{GetCorporateChangeString(o.coupon.term_premium)},
				{GetCorporatePercentString(o.coupon.total), available ? TC_WHITE : TC_GREY},
				{available ? GetCorporateMoneyString(o.max_face) : na},
				{available ? GetCorporateDateString(o.maturity) : na},
			});
		}
		panel.AddTable(std::move(offers));
		for (const std::string &reason : reasons) panel.AddText(GetString(STR_BANKING_BONDS_NOT_AVAILABLE, reason), TC_ORANGE);
		panel.AddText(GetString(STR_BANKING_BONDS_RULES, GetCorporatePercentString(BOND_UNDERWRITING_FEE), BOND_MIN_FACE, BOND_MAX_LEVERAGE.base() / BASIS_POINTS_PER_PERCENT, BOND_MAX_OUTSTANDING), TC_BLACK, FS_SMALL);
	}

	view.bonds = {};
	view.bond_ids.clear();
	view.redeem_refusals.clear();
	view.bonds.headers = {GetString(STR_BANKING_BONDS_COLUMN_BOND), GetString(STR_BANKING_BONDS_COLUMN_FACE), GetString(STR_BANKING_BONDS_COLUMN_COUPON), GetString(STR_BANKING_BONDS_COLUMN_NEXT_COUPON),
			GetString(STR_BANKING_BONDS_COLUMN_MATURITY), GetString(STR_BANKING_BONDS_COLUMN_OVERDUE), GetString(STR_BANKING_BONDS_COLUMN_REDEEM)};
	for (const BondInfo &info : GetCompanyBonds(view.company)) {
		const Bond &b = info.bond;
		const Money overdue = b.coupons_overdue + b.principal_overdue;
		view.bonds.AddRow({
			{GetString(STR_BANKING_BONDS_ID, b.id, b.term_years), TC_GOLD},
			{GetCorporateMoneyString(b.face)},
			{GetCorporatePercentString(b.coupon)},
			{b.HasMatured() ? na : GetString(STR_BANKING_DATED_AMOUNT, info.next_coupon_amount, GetCorporateDateString(b.next_coupon))},
			{GetCorporateDateString(b.maturity)},
			{overdue > 0 ? GetCorporateMoneyString(overdue) : na, overdue > 0 ? TC_RED : TC_WHITE},
			{info.redemption.IsAllowed() || info.redemption.refusal == DebtRefusal::NotEnoughCash ? GetCorporateMoneyString(-info.redemption.cash) : na},
		});
		view.bond_ids.push_back(b.id);
		view.redeem_refusals.push_back(info.redemption.IsAllowed() ? std::string{} : GetDebtRefusalReason(info.redemption.refusal));
	}
}

/**
 * Build the maturity ladder: what is overdue, the bank debt without a date, then by year what falls due
 * at the banks, to the bondholders, to lending companies and on a restructured loan.
 * @param view The view.
 */
void BuildMaturityPanel(BankingView &view)
{
	CorporatePanel &panel = view.ladder;
	panel.blocks.clear();
	const DebtMaturityLadder ladder = GetDebtMaturityLadder(view.company);
	const std::string na = GetCorporateNotApplicableString();
	const CompanyDisclosure &d = view.disclosure;
	auto money = [&na, &d](Money m) { return m != 0 ? GetCorporateFigureString(d, m) : na; };

	CorporateTable table;
	table.headers = {GetString(STR_BANKING_LADDER_COLUMN_WHEN), GetString(STR_BANKING_LADDER_COLUMN_BANKS), GetString(STR_BANKING_LADDER_COLUMN_BONDS), GetString(STR_BANKING_LADDER_COLUMN_LOANS),
			GetString(STR_BANKING_LADDER_COLUMN_RESTRUCTURED), GetString(STR_BANKING_LADDER_COLUMN_TOTAL)};
	table.AddRow({{GetString(STR_BANKING_LADDER_OVERDUE), TC_GOLD}, {}, {}, {}, {}, {money(ladder.overdue), ladder.overdue > 0 ? TC_RED : TC_WHITE}});
	table.AddRow({{GetString(STR_BANKING_LADDER_REVOLVING), TC_GOLD}, {money(ladder.revolving)}, {}, {}, {}, {money(ladder.revolving)}});
	for (const DebtMaturityRung &rung : ladder.years) {
		table.AddRow({{GetString(STR_JUST_INT, rung.year.base()), TC_GOLD}, {money(rung.banks)}, {money(rung.bonds)}, {money(rung.loans)}, {money(rung.restructured)}, {money(rung.GetTotal())}},
				&rung == &ladder.years.front());
	}
	const BalanceSheetSummary summary = GetBalanceSheetSummary(GetCompanyBalanceSheet(view.company, StockQueryBasis::LastValuation));
	table.AddRow({{GetString(STR_BANKING_LADDER_TOTAL_DEBT), TC_GOLD}, {}, {}, {}, {}, {GetCorporateFigureString(d, summary.total_debt)}}, true);
	panel.AddTable(std::move(table));

	const CompanyBalanceSheet sheet = GetCompanyBalanceSheet(view.company, StockQueryBasis::LastValuation);
	panel.AddText(GetString(STR_BANKING_LADDER_COVER, d.Figure(sheet.cash), d.Figure(GetCompanyBorrowingCapacity(view.company, StockQueryBasis::LastValuation))));
	panel.AddText(GetString(STR_BANKING_LADDER_NOTE), TC_BLACK, FS_SMALL);
}
