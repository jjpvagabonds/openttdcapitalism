/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_order_gui.h The order dialog of the corporate layer: choose an amount within what a
 * system accepts now, see the live quote and what the order would leave behind, confirm.
 *
 * The dialog is one window (#WC_CORPORATE_ORDER, one at a time) for every system; what it orders is a
 * #CorporateOrder, which the system's GUI implements over its own queries: the accepted range (a
 * Get...Range() query), the terms and consequences of an amount (a Preview...() query) and the command
 * to post. The dialog itself computes nothing: it reads and writes the amount (typed, or chosen with a
 * slider over the range, in whole steps), quotes again on every change and every invalidation of its
 * class, shows the terms and the verdict, and enables "confirm" only for a quote the system allows.
 */

#ifndef CORPORATE_ORDER_GUI_H
#define CORPORATE_ORDER_GUI_H

#include "corporate_gui_common.h"

/** How an order's amount is entered. */
enum class CorporateAmountKind : uint8_t {
	Count, ///< A whole number (shares).
	Money, ///< Money, typed in the player's currency.
	Price, ///< A price per share, typed in the player's currency with decimals (#SharePrice units).
	None, ///< No amount: the order is confirmed as it is (a merger, a filing, a redemption).
};

/** The amounts a system accepts for an order now. */
struct CorporateOrderRange {
	int64_t min = 1; ///< Smallest accepted amount.
	int64_t max = 0; ///< Largest accepted amount.
	int64_t step = 1; ///< Accepted amounts are whole multiples of this (the Crown Savings Bank lends in steps); the slider snaps to them.
	std::string refusal{}; ///< Why no amount is accepted, as a sentence; empty while the range is not empty.

	/**
	 * Check whether no amount is accepted.
	 * @return True when the range is empty.
	 */
	constexpr bool IsEmpty() const { return this->min > this->max; }
};

/** Most choices an order offers besides its amount (#CorporateOrderOption): rows of the dialog. */
static constexpr size_t CORPORATE_ORDER_MAX_OPTIONS = 6;

/**
 * One choice an order offers besides its amount, shown as a dropdown under it: the counterparty of a
 * loan, its rate and term, the bank that finances a bid, the shares a bid seeks. The order makes the
 * list from its system's queries (the allowed band, the companies, the holdings) and keeps the choice.
 */
struct CorporateOrderOption {
	std::string label{}; ///< What is chosen, e.g. "Financing".
	std::string tooltip{}; ///< What the choice means, for the dropdown's tooltip.
	std::vector<std::string> choices{}; ///< The choices, in the order of their indices; never empty.
	int selected = 0; ///< The index of the choice made.
};

/** The quote of an order for one amount, as the dialog shows it. */
struct CorporateOrderQuote {
	CorporateFigures terms{}; ///< The terms and the consequences; labels with "-" for an order refused before it was priced.
	std::string verdict{}; ///< Why the order is refused, a warning, or a note on it.
	TextColour verdict_colour = TC_BLACK; ///< Red for a refusal, orange for a warning, black for a note.
	bool allowed = false; ///< Whether the system accepts the order at this amount now.
};

/**
 * One order the dialog places: a system's GUI implements it over its queries and its command. The
 * dialog asks it for everything it shows; the order keeps whatever it needs (the companies, the
 * subject, the last preview).
 */
class CorporateOrder {
public:
	virtual ~CorporateOrder() = default;

	/**
	 * Get the dialog's caption.
	 * @return The caption, e.g. "Draw on Meridian Capital".
	 */
	virtual std::string GetCaption() const = 0;

	/**
	 * Get what the order does, in a few sentences, shown at the top of the dialog.
	 * @return The text.
	 */
	virtual std::string GetDescription() const = 0;

	/**
	 * Get the label of the confirm button.
	 * @return The label.
	 */
	virtual std::string GetConfirmLabel() const = 0;

	/**
	 * Get how the amount is entered.
	 * @return The kind; CorporateAmountKind::None hides the amount controls.
	 */
	virtual CorporateAmountKind GetAmountKind() const = 0;

	/**
	 * Get the label of the amount.
	 * @return The label, e.g. "Amount".
	 */
	virtual std::string GetAmountLabel() const { return {}; }

	/**
	 * Get the choices the order offers besides its amount, with the choice made; asked when the dialog
	 * opens, after every choice and at every invalidation (a counterparty may cease to exist).
	 * @return At most #CORPORATE_ORDER_MAX_OPTIONS options; none by default.
	 */
	virtual std::vector<CorporateOrderOption> GetOptions() const { return {}; }

	/**
	 * Make a choice; the dialog then asks for the range and the quote again.
	 * @param option The option, an index into GetOptions().
	 * @param choice The choice, an index into its choices.
	 */
	virtual void SelectOption([[maybe_unused]] size_t option, [[maybe_unused]] int choice) {}

	/**
	 * Get the amounts the system accepts now; asked when the dialog opens and at every invalidation.
	 * @return The range; for an order without an amount any non-empty range.
	 */
	virtual CorporateOrderRange GetRange() const = 0;

	/**
	 * Get the amount the dialog opens with.
	 * @param range The accepted amounts.
	 * @return The middle of the range by default, in whole steps.
	 */
	virtual int64_t GetDefaultAmount(const CorporateOrderRange &range) const;

	/**
	 * Get the line under the slider that says which amounts are accepted.
	 * @param range The accepted amounts.
	 * @return The text.
	 */
	virtual std::string GetRangeText(const CorporateOrderRange &range) const;

	/**
	 * Quote the order for an amount: its terms, its consequences and the verdict.
	 * @param amount The amount, in the order's unit.
	 * @param invalidation Why the quote is asked again (#CorporateInvalidation; #CI_CHANGED when the amount changed).
	 * @return The quote.
	 */
	virtual CorporateOrderQuote Quote(int64_t amount, int invalidation) = 0;

	/**
	 * Post the order's command with an amount the last quote allowed.
	 * @param amount The amount.
	 * @return True when the command was executed (or, in a network game, sent).
	 */
	virtual bool Post(int64_t amount) const = 0;

	/**
	 * Check whether the order still makes sense: the companies exist, the local company is the one that opened it.
	 * @return False when the dialog should close.
	 */
	virtual bool IsStillValid() const = 0;
};

void ShowCorporateOrderWindow(Window *parent, std::unique_ptr<CorporateOrder> order);

#endif /* CORPORATE_ORDER_GUI_H */
