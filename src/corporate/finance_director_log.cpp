/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file finance_director_log.cpp The finance director's decisions in words, for the debug log. */

#include "../stdafx.h"
#include "corporate_text.h"
#include "finance_director_calc.h"
#include "finance_director_log.h"
#include "stock_calc.h"

#include "../safeguards.h"

/**
 * Describe what an action does, for the log.
 * @param action The action.
 * @return The text, e.g. "buys 480 of company 1 at 212.50".
 */
static std::string DescribeWhat(const DirectorAction &action)
{
	switch (action.kind) {
		case DirectorActionKind::Ipo: return fmt::format("lists {} new shares at {}", action.amount, FormatLogPrice(action.price));
		case DirectorActionKind::Issue: return fmt::format("issues {} new shares at {}", action.amount, FormatLogPrice(action.price));
		case DirectorActionKind::Buyback: return fmt::format("buys back {} shares at {}", action.amount, FormatLogPrice(action.price));
		case DirectorActionKind::InjectFortune: return fmt::format("injects {} of the founder's fortune at {} per share", FormatLogMoney(action.amount), FormatLogPrice(action.price));
		case DirectorActionKind::SetDividend: return fmt::format("sets the dividend to {} (was {})", FormatLogPrice(SharePrice{action.amount}), FormatLogPrice(action.price));
		case DirectorActionKind::Buy: return fmt::format("buys {} of company {} at {}", action.amount, action.other, FormatLogPrice(action.price));
		case DirectorActionKind::Sell: return fmt::format("sells {} of company {} at {}", action.amount, action.other, FormatLogPrice(action.price));
		case DirectorActionKind::Merge: return fmt::format("merges company {}, net cost {}", action.other, FormatLogMoney(-action.cash));
		default: return "does nothing";
	}
}

/**
 * Describe why an action is taken, for the log: the rule and the figures it decided on.
 * @param action The action.
 * @param snapshot What the director saw.
 * @return The text, e.g. "outlook and dividend 3.1% a year, spare cash 1.2M".
 */
static std::string DescribeWhy(const DirectorAction &action, const DirectorSnapshot &snapshot)
{
	const DirectorOwnCompany &own = snapshot.own;
	const DirectorFinances finances = AssessDirectorFinances(own);
	const std::string spare = FormatLogMoney(finances.spare);
	const std::string founder = FormatLogPercent(GetStakeShare(own.founder_shares, own.total_shares));
	const std::string detail = FormatLogPercent(action.detail);
	const std::string_view signed_plus = action.detail > 0 ? "+" : "";
	switch (action.reason) {
		case DirectorReason::ListForCapital: return fmt::format("short of capital: loan {} of {}, spare cash {}; founder's stake {}{} once listed", FormatLogMoney(own.loan), FormatLogMoney(own.max_loan), spare, signed_plus, detail);
		case DirectorReason::ListWhileSharesAreDear: return fmt::format("shares are dear: the market pays {}; founder's stake {}{} once listed", FormatLogMultiple(snapshot.market_multiple), signed_plus, detail);
		case DirectorReason::ListAtOnce: return fmt::format("a raider lists as soon as it may; founder's stake {}{} once listed", signed_plus, detail);
		case DirectorReason::ListWhenCalm: return fmt::format("eligible for {} months, the economy is calm; founder's stake {}{} once listed", snapshot.memory.months_eligible + 1, signed_plus, detail);
		case DirectorReason::ListAfterWaiting: return fmt::format("eligible for {} months, waited long enough; founder's stake {}{} once listed", snapshot.memory.months_eligible + 1, signed_plus, detail);
		case DirectorReason::IssueForCapital: return fmt::format("short of capital: spare cash {}, market sentiment {}{}", spare, signed_plus, detail);
		case DirectorReason::IssueWhileSharesAreDear: return fmt::format("shares are dear: the market pays {}, sentiment {}{}, founder {}", FormatLogMultiple(snapshot.market_multiple), signed_plus, detail, founder);
		case DirectorReason::DividendStart: return fmt::format("pays out {} of earnings {}, retained earnings {}, spare cash {}", detail, FormatLogMoney(own.annual_earnings), FormatLogMoney(own.retained_earnings), spare);
		case DirectorReason::DividendRaise: return fmt::format("earnings {} allow {} payout, retained earnings {}, spare cash {}", FormatLogMoney(own.annual_earnings), detail, FormatLogMoney(own.retained_earnings), spare);
		case DirectorReason::DividendTrim: return fmt::format("earnings {} no longer cover the dividend", FormatLogMoney(own.annual_earnings));
		case DirectorReason::DividendCutCashTight: return fmt::format("cash tight: spare cash {}", spare);
		case DirectorReason::DividendCutProfits:
			if (own.arrears > 0) return fmt::format("in arrears with the banks ({} overdue): no dividends", FormatLogMoney(own.arrears));
			return fmt::format("retained earnings {} no longer cover a quarter of it", FormatLogMoney(own.retained_earnings));
		case DirectorReason::DividendDefence: return fmt::format("defence: company {} holds {}", action.other, detail);
		case DirectorReason::BuybackDefence: return fmt::format("defence: company {} holds {}, founder {}", action.other, detail, founder);
		case DirectorReason::InjectDefence: return fmt::format("defence: company {} holds {}, founder {}", action.other, detail, founder);
		case DirectorReason::BuyOutlook: return fmt::format("outlook and dividend {} a year, spare cash {}", detail, spare);
		case DirectorReason::BuyTowardsControl: return fmt::format("raid: stake {} after the purchase, spare cash {}", detail, spare);
		case DirectorReason::BuyToehold: return fmt::format("toehold: stake {} after the purchase, waiting for the founder to dilute, spare cash {}", detail, spare);
		case DirectorReason::SellOvervalued: return fmt::format("overvalued {}", detail);
		case DirectorReason::SellOutlook: return fmt::format("outlook and dividend {} a year", detail);
		case DirectorReason::SellForCash: return fmt::format("needs cash: spare cash {}", spare);
		case DirectorReason::SellWeakIssuer: return "the company stopped paying dividends or makes losses";
		case DirectorReason::MergeControlled: return fmt::format("controls {}, spare cash {}", detail, spare);
		default: return "no reason";
	}
}

/**
 * Describe an action for the log: what it does and why.
 * @param action The action.
 * @param snapshot What the director saw when it decided.
 * @return The text, e.g. "buys 480 of company 1 at 212.50 - outlook and dividend 3.1% a year, spare cash 1.2M".
 */
std::string DescribeDirectorAction(const DirectorAction &action, const DirectorSnapshot &snapshot)
{
	return fmt::format("{} - {}", DescribeWhat(action), DescribeWhy(action, snapshot));
}
