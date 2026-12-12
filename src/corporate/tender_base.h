/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file tender_base.h The game's book of tender offers and the shell around it. */

#ifndef TENDER_BASE_H
#define TENDER_BASE_H

#include "corporate_subsystem.h"
#include "tender_book.h"
#include "tender_func.h"

/** The tender offers of the game. */
extern TenderBook _tender_book;

/** Lifecycle and periodic callbacks of tender offers. */
extern const CorporateSubsystem _tender_subsystem;

TenderModels GetTenderModels();
TenderRefusal CheckTenderActor(CompanyID company);
void ApplyTenderSettlement(const TenderSettlement &settlement);
void ExecuteTenderAction(CompanyID company, const TenderRequest &request);

void RegisterTenderConsoleCommands();

/* The newspaper (tender_news.cpp): local display, nothing of it is saved. */
void AnnounceTenderEvent(const TenderEvent &event);
void RemindTenderHolders();

/** Number of sample items PostDealNewsSample() posts: the advice and news of deals between companies. */
static constexpr uint DEAL_NEWS_SAMPLES = 4;
void PostDealNewsSample(uint sample, CompanyID rival);

#endif /* TENDER_BASE_H */
