/*
 * This file is part of the TrinityCore Project. See AUTHORS file for Copyright information
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 2 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef TRINITYCORE_TRANSMOG_MGR_H
#define TRINITYCORE_TRANSMOG_MGR_H

#include "Common.h"
#include <span>

class Player;
struct ItemModifiedAppearanceEntry;
struct TransmogSetEntry;
struct TransmogSetItemEntry;
enum EquipmentSlots : uint8;


namespace TransmogMgr
{
void Load();
ItemModifiedAppearanceEntry const* GetItemModifiedAppearance(uint32 itemId, uint32 appearanceModId);
ItemModifiedAppearanceEntry const* GetDefaultItemModifiedAppearance(uint32 itemId);
std::span<TransmogSetEntry const* const> GetTransmogSetsForItemModifiedAppearance(uint32 itemModifiedAppearanceId);
std::span<TransmogSetItemEntry const* const> GetTransmogSetItems(uint32 transmogSetId);
}

#endif // TRINITYCORE_TRANSMOG_MGR_H
