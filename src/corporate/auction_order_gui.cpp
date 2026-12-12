/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file auction_order_gui.cpp The orders of auctions and sales in the order dialog (corporate_order_gui.h):
 * bid for a lot (the amount, from the reserve; what winning would do to the stake and its thresholds, and
 * to the cash, which pays in full at the close), withdraw a bid, and buy a whole company the court offers.
 * From PreviewAuctionBid(), GetAuctions(), GetCompaniesForSale() and GetCompanySaleTerms().
 */

#include "../stdafx.h"
#include "corporate_order_gui.h"
#include "debt_cmd.h"
#include "deal_gui.h"
#include "insolvency_func.h"

#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../economy_cmd.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Find an open auction as a company sees it.
 * @param viewer The company.
 * @param auction The auction.
 * @return The auction, if it is open.
 */
static std::optional<AuctionInfo> FindAuction(CompanyID viewer, uint32_t auction)
{
	for (const AuctionInfo &info : GetAuctions(viewer)) {
		if (info.id == auction) return info;
	}
	return std::nullopt;
}

/** A bid in an auction, or its withdrawal, placed by the local company. The amount is the bid. */
class AuctionBidOrder : public CorporateOrder {
	CompanyID company; ///< The bidder: the local company when the dialog opened.
	CollateralAction action; ///< Bid or withdraw the bid.
	uint32_t auction; ///< The auction.

	/**
	 * Check whether this places a bid.
	 * @return True for a bid, false for a withdrawal.
	 */
	bool IsBid() const { return this->action == CollateralAction::Bid; }

public:
	/**
	 * Create the order.
	 * @param company The bidder.
	 * @param action Bid or withdraw.
	 * @param auction The auction.
	 */
	AuctionBidOrder(CompanyID company, CollateralAction action, uint32_t auction) : company(company), action(action), auction(auction) {}

	std::string GetCaption() const override { return GetString(this->IsBid() ? STR_AUCTION_ORDER_BID_CAPTION : STR_AUCTION_ORDER_WITHDRAW_CAPTION, this->auction); }
	std::string GetConfirmLabel() const override { return GetString(this->IsBid() ? STR_AUCTION_ORDER_BID_CONFIRM : STR_AUCTION_ORDER_WITHDRAW_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return this->IsBid() ? CorporateAmountKind::Money : CorporateAmountKind::None; }
	std::string GetAmountLabel() const override { return GetString(STR_AUCTION_ORDER_BID); }

	std::string GetDescription() const override
	{
		const std::optional<AuctionInfo> info = FindAuction(this->company, this->auction);
		if (!info.has_value()) return {};
		return GetString(this->IsBid() ? STR_AUCTION_ORDER_BID_DESCRIPTION : STR_AUCTION_ORDER_WITHDRAW_DESCRIPTION, info->asset.quantity, GetCorporateCompanyName(info->asset.issuer), GetCorporateDateString(info->closes));
	}

	CorporateOrderRange GetRange() const override
	{
		if (!this->IsBid()) return {0, 0};
		const AuctionBidPreview probe = PreviewAuctionBid(this->company, this->auction, 0);
		CorporateOrderRange range{probe.reserve.base(), std::max(probe.cash_available, probe.reserve).base()};
		const DebtRefusal refusal = PreviewAuctionBid(this->company, this->auction, probe.reserve).refusal;
		if (refusal != DebtRefusal::None && refusal != DebtRefusal::NotEnoughCash) {
			range = {1, 0};
			range.refusal = GetDebtRefusalReason(refusal);
		}
		return range;
	}

	int64_t GetDefaultAmount(const CorporateOrderRange &range) const override
	{
		/* The bid placed before, else the reserve. */
		const std::optional<AuctionInfo> info = FindAuction(this->company, this->auction);
		if (info.has_value() && info->own_bid > 0) return info->own_bid.base();
		return range.min;
	}

	CorporateOrderQuote Quote(int64_t amount, [[maybe_unused]] int invalidation) override
	{
		CorporateOrderQuote quote;
		const std::string na = GetCorporateNotApplicableString();
		auto add = [&quote](StringID label, std::string value, TextColour colour = TC_WHITE) { quote.terms.push_back({GetString(label), std::move(value), colour}); };
		if (!this->IsBid()) {
			const DebtRefusal refusal = QuoteCollateralAction(this->company, CollateralAction::WithdrawBid, this->auction, Lender::End, {}, 0, StockQueryBasis::LastValuation);
			const std::optional<AuctionInfo> info = FindAuction(this->company, this->auction);
			add(STR_AUCTION_TERM_YOUR_BID, info.has_value() && info->own_bid > 0 ? GetCorporateMoneyString(info->own_bid) : na);
			quote.allowed = refusal == DebtRefusal::None;
			quote.verdict = quote.allowed ? GetString(STR_AUCTION_ORDER_VERDICT_WITHDRAW) : GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetDebtRefusalReason(refusal));
			quote.verdict_colour = quote.allowed ? TC_BLACK : TC_RED;
			return quote;
		}
		const AuctionBidPreview p = PreviewAuctionBid(this->company, this->auction, Money{amount});
		quote.allowed = p.refusal == DebtRefusal::None;
		add(STR_AUCTION_TERM_RESERVE, GetCorporateMoneyString(p.reserve));
		add(STR_AUCTION_TERM_VALUE, GetCorporateMoneyString(p.value_now));
		add(STR_AUCTION_TERM_PREMIUM, p.value_now > 0 ? GetCorporateChangeString(p.premium) : na);
		add(STR_AUCTION_TERM_CASH, GetChangeText(GetCorporateMoneyString(p.cash_available), GetCorporateMoneyString(p.cash_after)), p.cash_after < 0 ? TC_RED : TC_WHITE);
		const bool crosses = p.level_after != p.level_before;
		add(STR_AUCTION_TERM_STAKE, GetChangeText(GetCorporatePercentString(p.stake_before), GetCorporatePercentString(p.stake_after)), crosses ? TC_ORANGE : TC_WHITE);
		add(STR_AUCTION_TERM_LEVEL, p.level_after == StakeLevel::None ? na : GetString(STR_AUCTION_TERM_LEVEL_VALUE, GetStakeLevelName(p.level_after)), crosses ? TC_ORANGE : TC_WHITE);
		if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetDebtRefusalReason(p.refusal));
			quote.verdict_colour = TC_RED;
			return quote;
		}
		if (crosses && p.level_after == StakeLevel::Control) {
			quote.verdict = GetString(STR_AUCTION_ORDER_VERDICT_CONTROL);
			quote.verdict_colour = TC_ORANGE;
			return quote;
		}
		quote.verdict = GetString(STR_AUCTION_ORDER_VERDICT_BID);
		return quote;
	}

	bool Post(int64_t amount) const override
	{
		return Command<CMD_COLLATERAL>::Post(STR_ERROR_DEBT_ACTION_FAILED, this->action, this->auction, Lender::End, CompanyID::Invalid(), ShareCount{0}, Money{this->IsBid() ? amount : 0});
	}

	bool IsStillValid() const override
	{
		return this->company == _local_company && Company::IsValidID(this->company) && FindAuction(this->company, this->auction).has_value();
	}
};

/** A purchase of a whole company the court offers, placed by the local company. */
class BuyCompanyOrder : public CorporateOrder {
	CompanyID company; ///< The buyer: the local company when the dialog opened.
	CompanyID target; ///< The company for sale.

	/**
	 * Find the sale as the buyer sees it.
	 * @return The sale, if the company is still for sale.
	 */
	std::optional<CompanyForSale> GetSale() const
	{
		for (const CompanyForSale &sale : GetCompaniesForSale(this->company)) {
			if (sale.company == this->target) return sale;
		}
		return std::nullopt;
	}

public:
	/**
	 * Create the order.
	 * @param company The buyer.
	 * @param target The company for sale.
	 */
	BuyCompanyOrder(CompanyID company, CompanyID target) : company(company), target(target) {}

	std::string GetCaption() const override { return GetString(STR_AUCTION_ORDER_BUY_CAPTION, this->target); }
	std::string GetConfirmLabel() const override { return GetString(STR_AUCTION_ORDER_BUY_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return CorporateAmountKind::None; }
	CorporateOrderRange GetRange() const override { return {0, 0}; }
	std::string GetDescription() const override { return GetString(STR_AUCTION_ORDER_BUY_DESCRIPTION); }

	CorporateOrderQuote Quote([[maybe_unused]] int64_t amount, [[maybe_unused]] int invalidation) override
	{
		CorporateOrderQuote quote;
		const std::optional<CompanyForSale> sale = this->GetSale();
		if (!sale.has_value()) {
			quote.verdict = GetString(STR_AUCTION_ORDER_NOT_FOR_SALE);
			quote.verdict_colour = TC_RED;
			return quote;
		}
		const CompanySaleTerms terms = GetCompanySaleTerms(this->target);
		auto add = [&quote](StringID label, std::string value, TextColour colour = TC_WHITE) { quote.terms.push_back({GetString(label), std::move(value), colour}); };
		add(STR_AUCTION_TERM_PRICE, GetCorporateMoneyString(sale->price));
		add(STR_AUCTION_TERM_YOUR_CASH, GetCorporateMoneyString(GetAvailableMoney(this->company)), GetAvailableMoney(this->company) < sale->price ? TC_RED : TC_WHITE);
		add(STR_AUCTION_SALE_VEHICLES, GetString(STR_AUCTION_SALE_VEHICLES_VALUE, terms.vehicles, terms.value.vehicles));
		add(STR_AUCTION_SALE_HOLDINGS, GetCorporateMoneyString(terms.value.holdings));
		add(STR_AUCTION_SALE_RECEIVABLES, GetCorporateMoneyString(terms.value.receivables));
		add(STR_AUCTION_SALE_EARNINGS, GetString(STR_AUCTION_SALE_EARNINGS_VALUE, terms.value.annual_earnings, terms.value.earnings_value));
		add(STR_AUCTION_SALE_STAYS, GetString(STR_AUCTION_SALE_STAYS_VALUE, terms.cash, terms.debts));
		add(STR_AUCTION_SALE_UNTIL, GetCorporateDateString(sale->until));
		quote.allowed = sale->refusal == INVALID_STRING_ID;
		if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, sale->refusal == STR_ERROR_INSOLVENCY_NOT_ASKED ? GetString(STR_AUCTIONS_NOT_OFFERED_YET) : GetString(sale->refusal));
			quote.verdict_colour = TC_RED;
			return quote;
		}
		quote.verdict = GetString(STR_AUCTION_ORDER_VERDICT_BUY);
		quote.verdict_colour = TC_ORANGE;
		return quote;
	}

	bool Post([[maybe_unused]] int64_t amount) const override
	{
		return Command<CMD_BUY_COMPANY>::Post(STR_ERROR_CAN_T_BUY_COMPANY, this->target, false);
	}

	bool IsStillValid() const override
	{
		return this->company == _local_company && Company::IsValidID(this->company) && Company::IsValidID(this->target) && this->GetSale().has_value();
	}
};

/**
 * Open the order dialog of a bid by the local company, or of its withdrawal.
 * @param parent The window it is opened from; the dialog closes with it.
 * @param action CollateralAction::Bid or CollateralAction::WithdrawBid.
 * @param auction The auction.
 */
void ShowAuctionBidWindow(Window *parent, CollateralAction action, uint32_t auction)
{
	if (!Company::IsValidID(_local_company) || (action != CollateralAction::Bid && action != CollateralAction::WithdrawBid)) return;
	ShowCorporateOrderWindow(parent, std::make_unique<AuctionBidOrder>(_local_company, action, auction));
}

/**
 * Open the order dialog of a purchase of a whole company by the local company.
 * @param parent The window it is opened from; the dialog closes with it.
 * @param company The company for sale.
 */
void ShowBuyCompanyOrderWindow(Window *parent, CompanyID company)
{
	if (!Company::IsValidID(_local_company) || !Company::IsValidID(company)) return;
	ShowCorporateOrderWindow(parent, std::make_unique<BuyCompanyOrder>(_local_company, company));
}
