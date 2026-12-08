/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file collateral_order_gui.cpp The orders of collateral in the order dialog (corporate_order_gui.h):
 * pledge shares of another company to a bank that lends against them (the shares, and as options the
 * holding and the bank), and release a pledge the bank's loan no longer needs. The value, the lending
 * value and the bank's limit and room afterwards come from PreviewCollateralAction().
 */

#include "../stdafx.h"
#include "bank_calc.h"
#include "bank_func.h"
#include "banking_gui.h"
#include "corporate_order_gui.h"
#include "debt_cmd.h"
#include "deal_gui.h"

#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** The options of a pledge, in the order of its dropdowns. */
enum CollateralOption : uint8_t {
	CPO_HOLDING, ///< The holding pledged.
	CPO_BANK, ///< The bank it is pledged to.
};

/** A pledge of shares to a bank, placed by the local company. The amount is the shares. */
class CollateralPledgeOrder : public CorporateOrder {
	CompanyID company; ///< The pledgor: the local company when the dialog opened.
	CompanyID issuer; ///< Whose shares are pledged.
	Lender lender = Lender::End; ///< The bank.

	/**
	 * Get the holdings with shares free of pledges.
	 * @return The issuers, in the order of the portfolio.
	 */
	std::vector<CompanyID> GetHoldings() const
	{
		std::vector<CompanyID> list;
		for (const StockPosition &position : GetStockPortfolio(this->company)) {
			if (Company::IsValidID(position.issuer) && GetHoldingPledgeStatus(this->company, position.issuer).free > 0) list.push_back(position.issuer);
		}
		return list;
	}

	/**
	 * Get the banks that lend against pledged shares.
	 * @return The banks.
	 */
	static std::vector<Lender> GetBanks()
	{
		std::vector<Lender> list;
		for (Lender bank = Lender::CrownSavings; bank != Lender::End; bank = static_cast<Lender>(to_underlying(bank) + 1)) {
			if (GetLenderProfile(bank).collateral_advance > BASIS_POINTS_NONE) list.push_back(bank);
		}
		return list;
	}

public:
	/**
	 * Create the order.
	 * @param company The pledgor.
	 * @param issuer Whose shares to pledge; invalid for the first holding.
	 */
	CollateralPledgeOrder(CompanyID company, CompanyID issuer) : company(company), issuer(issuer)
	{
		const std::vector<CompanyID> holdings = this->GetHoldings();
		if (std::ranges::find(holdings, this->issuer) == holdings.end()) this->issuer = holdings.empty() ? CompanyID::Invalid() : holdings.front();
		const std::vector<Lender> banks = GetBanks();
		/* The bank that lends the most against them opens first: the aggressive one. */
		if (!banks.empty()) this->lender = banks.back();
	}

	std::string GetCaption() const override { return GetString(STR_COLLATERAL_ORDER_PLEDGE_CAPTION); }
	std::string GetConfirmLabel() const override { return GetString(STR_COLLATERAL_ORDER_PLEDGE_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return CorporateAmountKind::Count; }
	std::string GetAmountLabel() const override { return GetString(STR_COLLATERAL_ORDER_SHARES); }
	std::string GetDescription() const override { return GetString(STR_COLLATERAL_ORDER_PLEDGE_DESCRIPTION); }

	CorporateOrderRange GetRange() const override
	{
		if (!Company::IsValidID(this->issuer)) {
			CorporateOrderRange none;
			none.refusal = GetString(STR_COLLATERAL_ORDER_NO_HOLDING);
			return none;
		}
		const HoldingPledgeStatus status = GetHoldingPledgeStatus(this->company, this->issuer);
		CorporateOrderRange range{1, status.free.base()};
		if (range.IsEmpty()) range.refusal = GetDebtRefusalReason(DebtRefusal::NotEnoughFreeAssets);
		return range;
	}

	int64_t GetDefaultAmount(const CorporateOrderRange &range) const override
	{
		/* The whole free holding: a bank lends against all of it. */
		return std::max(range.max, range.min);
	}

	std::vector<CorporateOrderOption> GetOptions() const override
	{
		std::vector<CorporateOrderOption> options(2);
		CorporateOrderOption &holding = options[CPO_HOLDING];
		holding.label = GetString(STR_COLLATERAL_ORDER_HOLDING);
		holding.tooltip = GetString(STR_COLLATERAL_ORDER_HOLDING_TOOLTIP);
		const std::vector<CompanyID> holdings = this->GetHoldings();
		for (size_t i = 0; i < holdings.size(); i++) {
			holding.choices.push_back(GetString(STR_COLLATERAL_ORDER_HOLDING_CHOICE, GetCorporateCompanyName(holdings[i]), GetHoldingPledgeStatus(this->company, holdings[i]).free.base()));
			if (holdings[i] == this->issuer) holding.selected = static_cast<int>(i);
		}
		if (holding.choices.empty()) holding.choices.push_back(GetString(STR_COLLATERAL_ORDER_NO_HOLDING_SHORT));

		CorporateOrderOption &bank = options[CPO_BANK];
		bank.label = GetString(STR_COLLATERAL_ORDER_BANK);
		bank.tooltip = GetString(STR_COLLATERAL_ORDER_BANK_TOOLTIP);
		const std::vector<Lender> banks = GetBanks();
		for (size_t i = 0; i < banks.size(); i++) {
			bank.choices.push_back(GetString(STR_COLLATERAL_ORDER_BANK_CHOICE, GetLenderNameString(banks[i]), GetCorporatePercentString(GetLenderProfile(banks[i]).collateral_advance)));
			if (banks[i] == this->lender) bank.selected = static_cast<int>(i);
		}
		return options;
	}

	void SelectOption(size_t option, int choice) override
	{
		if (option == CPO_HOLDING) {
			const std::vector<CompanyID> holdings = this->GetHoldings();
			if (choice >= 0 && choice < static_cast<int>(holdings.size())) this->issuer = holdings[choice];
		} else if (option == CPO_BANK) {
			const std::vector<Lender> banks = GetBanks();
			if (choice >= 0 && choice < static_cast<int>(banks.size())) this->lender = banks[choice];
		}
	}

	CorporateOrderQuote Quote(int64_t amount, [[maybe_unused]] int invalidation) override
	{
		const AssetRef asset{AssetKind::Shares, this->issuer, amount};
		const CollateralPreview preview = PreviewCollateralAction(this->company, CollateralAction::Pledge, 0, this->lender, asset, StockQueryBasis::LastValuation);
		CorporateOrderQuote quote;
		quote.allowed = preview.quote.IsAllowed();
		const std::string na = GetCorporateNotApplicableString();
		auto add = [&quote](StringID label, std::string value, TextColour colour = TC_WHITE) { quote.terms.push_back({GetString(label), std::move(value), colour}); };
		const BankFacilityTerms terms = GetBankFacilityTerms(this->company, this->lender, StockQueryBasis::LastValuation);
		add(STR_COLLATERAL_TERM_VALUE, quote.allowed ? GetCorporateMoneyString(preview.quote.value) : na);
		add(STR_COLLATERAL_TERM_LENDING_VALUE, quote.allowed ? GetCorporateMoneyString(preview.quote.lending_value) : na);
		add(STR_COLLATERAL_TERM_LIMIT, quote.allowed ? GetChangeText(GetCorporateMoneyString(terms.limit.limit), GetCorporateMoneyString(preview.quote.limit_after)) : na);
		add(STR_COLLATERAL_TERM_AVAILABLE, quote.allowed ? GetChangeText(GetCorporateMoneyString(terms.available), GetCorporateMoneyString(preview.available_after)) : na);
		if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetDebtRefusalReason(preview.quote.refusal));
			quote.verdict_colour = TC_RED;
			return quote;
		}
		quote.verdict = GetString(STR_COLLATERAL_ORDER_VERDICT_PLEDGE, GetLenderNameString(this->lender));
		return quote;
	}

	bool Post(int64_t amount) const override
	{
		return Command<CMD_COLLATERAL>::Post(STR_ERROR_DEBT_ACTION_FAILED, CollateralAction::Pledge, uint32_t{0}, this->lender, this->issuer, ShareCount{amount}, Money{0});
	}

	bool IsStillValid() const override
	{
		return this->company == _local_company && Company::IsValidID(this->company) && IsBankingEnabled();
	}
};

/** A release of a pledge to a bank, placed by the local company. */
class CollateralReleaseOrder : public CorporateOrder {
	CompanyID company; ///< The pledgor: the local company when the dialog opened.
	uint32_t lien; ///< The lien.

	/**
	 * Find the lien.
	 * @return The lien, if it still exists.
	 */
	std::optional<LienInfo> GetLien() const
	{
		for (const LienInfo &info : GetCompanyLiens(this->company)) {
			if (info.lien.id == this->lien && info.lien.owner == this->company) return info;
		}
		return std::nullopt;
	}

public:
	/**
	 * Create the order.
	 * @param company The pledgor.
	 * @param lien The lien.
	 */
	CollateralReleaseOrder(CompanyID company, uint32_t lien) : company(company), lien(lien) {}

	std::string GetCaption() const override { return GetString(STR_COLLATERAL_ORDER_RELEASE_CAPTION); }
	std::string GetConfirmLabel() const override { return GetString(STR_COLLATERAL_ORDER_RELEASE_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return CorporateAmountKind::None; }
	CorporateOrderRange GetRange() const override { return {0, 0}; }

	std::string GetDescription() const override
	{
		const std::optional<LienInfo> info = this->GetLien();
		if (!info.has_value()) return {};
		return GetString(STR_COLLATERAL_ORDER_RELEASE_DESCRIPTION, info->lien.asset.quantity, GetCorporateCompanyName(info->lien.asset.issuer), GetCreditorName(info->lien.creditor, info->lien.debt));
	}

	CorporateOrderQuote Quote([[maybe_unused]] int64_t amount, [[maybe_unused]] int invalidation) override
	{
		const CollateralPreview preview = PreviewCollateralAction(this->company, CollateralAction::Release, this->lien, Lender::End, {}, StockQueryBasis::LastValuation);
		const std::optional<LienInfo> info = this->GetLien();
		CorporateOrderQuote quote;
		quote.allowed = preview.quote.IsAllowed();
		const std::string na = GetCorporateNotApplicableString();
		auto add = [&quote](StringID label, std::string value, TextColour colour = TC_WHITE) { quote.terms.push_back({GetString(label), std::move(value), colour}); };
		add(STR_COLLATERAL_TERM_VALUE, info.has_value() ? GetCorporateMoneyString(info->value) : na);
		add(STR_COLLATERAL_TERM_LENDING_VALUE, info.has_value() ? GetCorporateMoneyString(info->lending_value) : na);
		add(STR_COLLATERAL_TERM_OWED, info.has_value() ? GetCorporateMoneyString(info->owed) : na);
		if (info.has_value() && info->lien.creditor.kind == CreditorKind::Bank) {
			const BankFacilityTerms terms = GetBankFacilityTerms(this->company, info->lien.creditor.lender, StockQueryBasis::LastValuation);
			add(STR_COLLATERAL_TERM_AVAILABLE, quote.allowed ? GetChangeText(GetCorporateMoneyString(terms.available), GetCorporateMoneyString(preview.available_after)) : na);
		}
		if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetDebtRefusalReason(preview.quote.refusal));
			quote.verdict_colour = TC_RED;
			return quote;
		}
		quote.verdict = GetString(STR_COLLATERAL_ORDER_VERDICT_RELEASE);
		return quote;
	}

	bool Post([[maybe_unused]] int64_t amount) const override
	{
		return Command<CMD_COLLATERAL>::Post(STR_ERROR_DEBT_ACTION_FAILED, CollateralAction::Release, this->lien, Lender::End, CompanyID::Invalid(), ShareCount{0}, Money{0});
	}

	bool IsStillValid() const override
	{
		return this->company == _local_company && Company::IsValidID(this->company) && this->GetLien().has_value();
	}
};

/**
 * Open the order dialog of a pledge or a release by the local company.
 * @param parent The window it is opened from; the dialog closes with it.
 * @param action CollateralAction::Pledge or CollateralAction::Release.
 * @param subject The lien (release).
 * @param issuer Whose shares to pledge first (pledge); invalid for the first holding.
 */
void ShowCollateralOrderWindow(Window *parent, CollateralAction action, uint32_t subject, CompanyID issuer)
{
	const CompanyID company = _local_company;
	if (!Company::IsValidID(company)) return;
	if (action == CollateralAction::Pledge) ShowCorporateOrderWindow(parent, std::make_unique<CollateralPledgeOrder>(company, issuer));
	if (action == CollateralAction::Release) ShowCorporateOrderWindow(parent, std::make_unique<CollateralReleaseOrder>(company, subject));
}
