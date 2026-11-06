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

#include "AreaTrigger.h"
#include "AreaTriggerAI.h"
#include "AreaTriggerDataStore.h"
#include "AreaTriggerPackets.h"
#include "CellImpl.h"
#include "Chat.h"
#include "Containers.h"
#include "CreatureAISelector.h"
#include "DB2Stores.h"
#include "G3DPosition.hpp"
#include "GameTime.h"
#include "GridNotifiersImpl.h"
#include "Language.h"
#include "Log.h"
#include "MapUtils.h"
#include "Object.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "PhasingHandler.h"
#include "Player.h"
#include "RestMgr.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Spline.h"
#include "Transport.h"
#include "Unit.h"
#include "UpdateData.h"
#include "ZoneScript.h"
#include "advstd.h"
#include <G3D/AABox.h>
#include <G3D/Box.h>
#include <G3D/CollisionDetection.h>
#include <G3D/CoordinateFrame.h>
#include <G3D/Cylinder.h>
#include <G3D/Quat.h>
#include <bit>

enum class MovementUpdateResult
{
    None,
    Moved,
    Arrived
};

struct AreaTrigger::MovementUpdateWorldResult
{
    MovementUpdateResult Status;
    ::Position Position;
    G3D::Quat Rotation;
};

struct AreaTrigger::MovementUpdateLocalResult
{
    MovementUpdateResult Status;
    G3D::Vector3 Position;
    G3D::Vector3 Rotation;
};

AreaTrigger::AreaTrigger() : WorldObject(false), MapObject(), _spawnId(0), _aurEff(nullptr),
    _duration(0), _totalDuration(0), _timeCreated(0), _verticesUpdatePreviousOrientation(std::numeric_limits<float>::infinity()),
    _isRemoved(false), _reachedDestination(true), _lastSplineIndex(0), _movementTime(0), _flags(AreaTriggerFieldFlags::None),
    _areaTriggerCreateProperties(nullptr), _areaTriggerTemplate(nullptr)
{
    m_objectType |= TYPEMASK_AREATRIGGER;
    m_objectTypeId = TYPEID_AREATRIGGER;

    m_updateFlag = UPDATEFLAG_STATIONARY_POSITION | UPDATEFLAG_AREATRIGGER;

    m_valuesCount = AREATRIGGER_END;
    _dynamicValuesCount = AREATRIGGER_DYNAMIC_END;
}

AreaTrigger::~AreaTrigger()
{
}

void AreaTrigger::AddToWorld()
{
    ///- Register the AreaTrigger for guid lookup and for caster
    if (!IsInWorld())
    {
        if (m_zoneScript)
            m_zoneScript->OnAreaTriggerCreate(this);

        GetMap()->GetObjectsStore().Insert<AreaTrigger>(this);
        if (_spawnId)
            GetMap()->GetAreaTriggerBySpawnIdStore().insert(std::make_pair(_spawnId, this));

        WorldObject::AddToWorld();
    }
}

void AreaTrigger::RemoveFromWorld()
{
    ///- Remove the AreaTrigger from the accessor and from all lists of objects in world
    if (IsInWorld())
    {
        if (m_zoneScript)
            m_zoneScript->OnAreaTriggerRemove(this);

        _isRemoved = true;

        if (Unit* caster = GetCaster())
            caster->_UnregisterAreaTrigger(this);

        _ai->OnRemove();

        // Handle removal of all units, calling OnUnitExit & deleting auras if needed
        HandleUnitEnterExit({}, AreaTriggerExitReason::ByExpire);

        WorldObject::RemoveFromWorld();

        if (IsStaticSpawn())
            Trinity::Containers::MultimapErasePair(GetMap()->GetAreaTriggerBySpawnIdStore(), _spawnId, this);
        GetMap()->GetObjectsStore().Remove<AreaTrigger>(this);
    }
}

void AreaTrigger::PlaySpellVisual(uint32 spellVisualId) const
{
    WorldPackets::AreaTrigger::AreaTriggerPlaySpellVisual packet;
    packet.AreaTriggerGUID = GetGUID();
    packet.SpellVisualID = spellVisualId;
    SendMessageToSet(packet.Write(), false);
}

bool AreaTrigger::Create(AreaTriggerCreatePropertiesId areaTriggerCreatePropertiesId, Map* map, Position const& pos, int32 duration, AreaTriggerSpawn const* spawnData /* nullptr */, Unit* caster /*= nullptr*/, Unit* target /*= nullptr*/, uint32 spellXSpellVisualId /*= { 0, 0 }*/, SpellInfo const* spellInfo /*= nullptr*/, Spell* spell /*= nullptr*/, AuraEffect const* aurEff /*= nullptr*/)
{
    _targetGuid = target ? target->GetGUID() : ObjectGuid::Empty;
    _aurEff = aurEff;

    SetMap(map);
    Relocate(pos);
    RelocateStationaryPosition(pos);
    if (!IsPositionValid())
    {
        TC_LOG_ERROR("entities.areatrigger", "AreaTrigger (AreaTriggerCreatePropertiesId: (Id: {}, IsCustom: {})) not created. Invalid coordinates (X: {} Y: {})", areaTriggerCreatePropertiesId.Id, uint32(areaTriggerCreatePropertiesId.IsCustom), GetPositionX(), GetPositionY());
        return false;
    }

    _areaTriggerCreateProperties = sAreaTriggerDataStore->GetAreaTriggerCreateProperties(areaTriggerCreatePropertiesId);
    if (!_areaTriggerCreateProperties)
    {
        TC_LOG_ERROR("entities.areatrigger", "AreaTrigger (AreaTriggerCreatePropertiesId: (Id: {}, IsCustom: {})) not created. Invalid areatrigger create properties id", areaTriggerCreatePropertiesId.Id, uint32(areaTriggerCreatePropertiesId.IsCustom));
        return false;
    }

    SetZoneScript();

    _areaTriggerTemplate = _areaTriggerCreateProperties->Template;

    _Create(ObjectGuid::Create<HighGuid::AreaTrigger>(GetMapId(), GetTemplate() ? GetTemplate()->Id.Id : 0, GetMap()->GenerateLowGuid<HighGuid::AreaTrigger>()));

    if (GetTemplate())
        SetEntry(GetTemplate()->Id.Id);

    SetObjectScale(1.0f);
    SetDuration(duration);

    _shape = GetCreateProperties()->Shape;

    if (caster)
        SetGuidValue(AREATRIGGER_CASTER, caster->GetGUID());
    if (spell)
        SetGuidValue(AREATRIGGER_CREATING_EFFECT_GUID, spell->m_castId);
    if (spellInfo && !IsStaticSpawn())
        SetUInt32Value(AREATRIGGER_SPELLID, spellInfo->Id);
    if (spellInfo)
        SetUInt32Value(AREATRIGGER_SPELL_FOR_VISUALS, spellInfo->Id);
    SetUInt32Value(AREATRIGGER_SPELL_X_SPELL_VISUAL_ID, spellXSpellVisualId);
    if (!IsStaticSpawn())
        SetUInt32Value(AREATRIGGER_TIME_TO_TARGET_SCALE, GetCreateProperties()->TimeToTargetScale != 0 ? GetCreateProperties()->TimeToTargetScale : GetUInt32Value(AREATRIGGER_DURATION));

    SetFloatValue(AREATRIGGER_BOUNDS_RADIUS_2D, GetCreateProperties()->Shape.GetMaxSearchRadius());
    SetUInt32Value(AREATRIGGER_DECAL_PROPERTIES_ID, GetCreateProperties()->DecalPropertiesId);

    if (IsServerSide())
        SetUInt32Value(AREATRIGGER_DECAL_PROPERTIES_ID, 24); // Blue decal, for .debug areatrigger visibility

    SetOverrideCurve(AREATRIGGER_EXTRA_SCALE_CURVE, 1.0f);


    if (caster)
    {
        if (Player const* modOwner = caster->GetSpellModOwner())
        {
            float multiplier = 1.0f;
            int32 flat = 0;
            modOwner->GetSpellModValues(spellInfo, SpellModOp::Radius, spell, GetUInt32Value(AREATRIGGER_BOUNDS_RADIUS_2D), &flat, &multiplier);
            if (multiplier != 1.0f)
            {
                OverrideCurveData overrideScale;
                overrideScale.Curve = multiplier;
                SetOverrideCurve(AREATRIGGER_OVERRIDE_SCALE_CURVE, overrideScale);
            }
        }
    }

    if (caster)
        PhasingHandler::InheritPhaseShift(this, caster);
    else if (IsStaticSpawn() && spawnData)
    {
        if (spawnData->phaseUseFlags || spawnData->phaseId || spawnData->phaseGroup)
            PhasingHandler::InitDbPhaseShift(GetPhaseShift(), spawnData->phaseUseFlags, spawnData->phaseId, spawnData->phaseGroup);
    }

    if (target && aurEff)
    {
        m_movementInfo.transport.guid = target->GetGUID();
    }

    // movement on transport of areatriggers on unit is handled by themself
    TransportBase* transport = nullptr;
    if (caster)
    {
        transport = m_movementInfo.transport.guid.IsEmpty() ? caster->GetTransport() : nullptr;
        if (transport)
        {
            // This object must be added to transport before adding to map for the client to properly display it
            transport->AddPassenger(this, transport->GetPositionOffsetTo(pos));
        }
    }

    if (!IsStaticSpawn())
        UpdatePositionData();

    std::visit([&]<typename MovementType>(MovementType const& movement)
    {
        if constexpr (std::is_same_v<MovementType, AreaTriggerOrbitInfo>)
        {
            AreaTriggerOrbitInfo orbit = movement;
            if (target && aurEff)
                orbit.PathTarget = target->GetGUID();
            else
                orbit.Center = pos;

            this->InitOrbit(orbit);
        }
        else if constexpr (std::is_same_v<MovementType, AreaTriggerCreateProperties::SplineInfo>)
            this->InitSplineOffsets(movement);
    }, GetCreateProperties()->Movement);

    SetRollPitchYaw(GetCreateProperties()->RollPitchYaw, GetCreateProperties()->TargetRollPitchYaw);

    AI_Initialize();

    UpdateDynamicShapeFlag();

    // Calculate initial position and rotation
    {
        auto [_, movedPos, movedRot] = CalculateWorldPositionAndRotation();
        Relocate(movedPos);
        _rotation = { movedRot.x, movedRot.y, movedRot.z, movedRot.w };
    }

    UpdateShape();

    if (!IsStaticSpawn())
    {
        if (!GetMap()->AddToMap(this))
        {
            // Returning false will cause the object to be deleted - remove from transport
            if (transport)
                transport->RemovePassenger(this);
            return false;
        }
    }

    if (caster)
    {
        caster->_RegisterAreaTrigger(this);
        if (spellInfo && GetCreateProperties()->MaxSummons)
        {
            int32 maxSummons = *GetCreateProperties()->MaxSummons;
            if (Player* spellModOwner = caster->GetSpellModOwner())
                spellModOwner->ApplySpellMod(spellInfo, SpellModOp::AreaTriggerMaxSummons, maxSummons, spell);

            std::vector<AreaTrigger*> areaTriggers = caster->GetAreaTriggers([createProperties = GetCreateProperties()](AreaTrigger const* at)
            {
                return at->GetCreateProperties() == createProperties;
            });
            if (std::ssize(areaTriggers) > maxSummons)
            {
                AreaTrigger* oldestAreaTriggger = std::ranges::min(areaTriggers, std::ranges::less(),
                    [](AreaTrigger const* at) { return at->GetCreateTime(); });
                oldestAreaTriggger->Remove();
            }
        }
    }

    _ai->OnCreate(spell);

    return true;
}

AreaTrigger* AreaTrigger::CreateAreaTrigger(AreaTriggerCreatePropertiesId areaTriggerCreatePropertiesId, Position const& pos, int32 duration, Unit * caster, Unit * target, uint32 spellXSpellVisualID /*= { 0, 0 }*/, SpellInfo const* spellInfo /*= nullptr*/, Spell* spell /*= nullptr*/, AuraEffect const* aurEff /*= nullptr*/)
{
    AreaTrigger* at = new AreaTrigger();
    if (!at->Create(areaTriggerCreatePropertiesId, caster->GetMap(), pos, duration, nullptr, caster, target, spellXSpellVisualID, spellInfo, spell, aurEff))
    {
        delete at;
        return nullptr;
    }

    return at;
}

ObjectGuid AreaTrigger::CreateNewMovementForceId(Map* map, uint32 areaTriggerId)
{
    return ObjectGuid::Create<HighGuid::AreaTrigger>(map->GetId(), areaTriggerId, map->GenerateLowGuid<HighGuid::AreaTrigger>());
}

bool AreaTrigger::LoadFromDB(ObjectGuid::LowType spawnId, Map* map, bool /*addToMap*/, bool /*allowDuplicate*/)
{
    _spawnId = spawnId;

    AreaTriggerSpawn const* spawnData = sAreaTriggerDataStore->GetAreaTriggerSpawn(spawnId);
    if (!spawnData)
        return false;

    AreaTriggerCreateProperties const* createProperties = sAreaTriggerDataStore->GetAreaTriggerCreateProperties(spawnData->Id);
    if (!createProperties)
        return false;

    return Create(spawnData->Id, map, spawnData->spawnPoint, -1, spawnData);
}

void AreaTrigger::Update(uint32 diff)
{
    WorldObject::Update(diff);

    if (!IsStaticSpawn())
        UpdatePositionAndRotation();

    if (GetDuration() != -1)
    {
        if (GetDuration() > int32(diff))
            _UpdateDuration(_duration - diff);
        else
        {
            Remove(); // expired
            return;
        }
    }

    _ai->OnUpdate(diff);

    UpdateTargetList();
}

void AreaTrigger::Remove()
{
    if (IsInWorld())
    {
        AddObjectToRemoveList(); // calls RemoveFromWorld
    }
}

uint32 AreaTrigger::GetTimeSinceCreated() const
{
    uint32 now = GameTime::GetGameTimeMS();
    if (now >= _timeCreated)
        return now - _timeCreated;
    return 0;
}

void AreaTrigger::SetOverrideScaleCurve(float overrideScale)
{
    SetOverrideCurve(AREATRIGGER_OVERRIDE_SCALE_CURVE, overrideScale);
    UpdateDynamicShapeFlag();
}

void AreaTrigger::SetOverrideScaleCurve(std::array<DBCPosition2D, 2> const& points, Optional<uint32> startTimeOffset, CurveInterpolationMode interpolation)
{
    SetOverrideCurve(AREATRIGGER_OVERRIDE_SCALE_CURVE, points, startTimeOffset, interpolation);
}

void AreaTrigger::ClearOverrideScaleCurve()
{
    ClearOverrideCurve(AREATRIGGER_OVERRIDE_SCALE_CURVE);
    UpdateDynamicShapeFlag();
}

void AreaTrigger::SetExtraScaleCurve(float extraScale)
{
    SetOverrideCurve(AREATRIGGER_EXTRA_SCALE_CURVE, extraScale);
    UpdateDynamicShapeFlag();
}

void AreaTrigger::SetExtraScaleCurve(std::array<DBCPosition2D, 2> const& points, Optional<uint32> startTimeOffset, CurveInterpolationMode interpolation)
{
    SetOverrideCurve(AREATRIGGER_EXTRA_SCALE_CURVE, points, startTimeOffset, interpolation);
}

void AreaTrigger::ClearExtraScaleCurve()
{
    ClearOverrideCurve(AREATRIGGER_EXTRA_SCALE_CURVE);
    UpdateDynamicShapeFlag();
}

void AreaTrigger::SetRollPitchYaw(float roll, float pitch, float yaw,
    Optional<float> targetRoll, Optional<float> targetPitch, Optional<float> targetYaw)
{
    TaggedPosition<Position::XYZ> rollPitchYaw = { roll, pitch, yaw };
    Optional<TaggedPosition<Position::XYZ>> targetRollPitchYaw;

    if (targetRoll && targetPitch && targetYaw)
        targetRollPitchYaw.emplace(*targetRoll, *targetPitch, *targetYaw);

    SetRollPitchYaw(rollPitchYaw, targetRollPitchYaw);
}

void AreaTrigger::SetRollPitchYaw(TaggedPosition<Position::XYZ> const& rollPitchYaw, Optional<TaggedPosition<Position::XYZ>> const& targetRollPitchYaw)
{
    if (targetRollPitchYaw)
    {
    }
    else
    {
        UpdateDynamicShapeFlag();
    }
}

void AreaTrigger::SetDuration(int32 newDuration)
{
    _duration = newDuration;
    _totalDuration = newDuration;

    // negative duration (permanent areatrigger) sent as 0
    SetUInt32Value(AREATRIGGER_DURATION, std::max(newDuration, 0));
}

void AreaTrigger::_UpdateDuration(int32 newDuration)
{
    _duration = newDuration;

    // should be sent in object create packets only
    m_uint32Values[AREATRIGGER_DURATION] = _duration;
}

float AreaTrigger::CalcCurrentScale() const
{
    float scale = 1.0f;
    if (GetUInt32Value(AREATRIGGER_OVERRIDE_SCALE_CURVE + AsUnderlyingType(OVERRIDE_ACTIVE_OFFSET)))
        scale *= std::max(GetOverrideCurveValue(AREATRIGGER_OVERRIDE_SCALE_CURVE, GetUInt32Value(AREATRIGGER_TIME_TO_TARGET_SCALE)), 0.000001f);
    else if (_areaTriggerCreateProperties->ScaleCurveId)
        scale *= std::max(sDB2Manager.GetCurveValueAt(_areaTriggerCreateProperties->ScaleCurveId, GetOverrideCurveProgress(AREATRIGGER_OVERRIDE_SCALE_CURVE, GetUInt32Value(AREATRIGGER_TIME_TO_TARGET_SCALE))), 0.000001f);

    scale *= std::max(GetOverrideCurveValue(AREATRIGGER_EXTRA_SCALE_CURVE, GetUInt32Value(AREATRIGGER_TIME_TO_TARGET_EXTRA_SCALE)), 0.000001f);

    return scale;
}

float AreaTrigger::GetOverrideCurveProgress(uint16 scaleCurveAt, uint32 timeTo) const
{
    if (!timeTo)
        return 1.0f;

    return std::clamp(float(GetTimeSinceCreated() - GetUInt32Value(scaleCurveAt + START_TIME_OFFSET)) / float(timeTo), 0.0f, 1.0f);
}

float AreaTrigger::GetOverrideCurveValueAtProgress(uint16 scaleCurveAt, float x) const
{
    ASSERT(GetUInt32Value(scaleCurveAt + OVERRIDE_ACTIVE_OFFSET), "OverrideCurve must be active to evaluate it");

    // unpack ParameterCurve
    uint32 parameterCurve = GetUInt32Value(scaleCurveAt + PARAMETER_CURVE_OFFSET);
    if (parameterCurve & 1)
        return std::bit_cast<float>(parameterCurve & ~1);

    std::array<DBCPosition2D, 2> points;

    points[0] = { .X = GetFloatValue(scaleCurveAt + POINT1_X_OFFSET), .Y = GetFloatValue(scaleCurveAt + POINT1_Y_OFFSET)};
    points[1] = { .X = GetFloatValue(scaleCurveAt + POINT2_Y_OFFSET), .Y = GetFloatValue(scaleCurveAt + POINT2_Y_OFFSET)};


    CurveInterpolationMode mode = CurveInterpolationMode(parameterCurve >> 1 & 0x7);
    std::size_t pointCount = parameterCurve >> 24 & 0xFF;

    return sDB2Manager.GetCurveValueAt(mode, std::span(points.begin(), pointCount), x);
}

float AreaTrigger::GetOverrideCurveValue(uint16 scaleCurveAt, uint32 timeTo) const
{
    return GetOverrideCurveValueAtProgress(scaleCurveAt, GetOverrideCurveProgress(scaleCurveAt, timeTo));
}

void AreaTrigger::SetOverrideCurve(uint16 scaleCurveAt, float constantValue)
{
    OverrideCurveData curveTemplate;
    curveTemplate.Curve = constantValue;
    SetOverrideCurve(scaleCurveAt, curveTemplate);
}

void AreaTrigger::SetOverrideCurve(uint16 scaleCurveAt, std::array<DBCPosition2D, 2> const& points,
    Optional<uint32> startTimeOffset, CurveInterpolationMode interpolation)
{
    OverrideCurveData curveTemplate;
    curveTemplate.StartTimeOffset = startTimeOffset.value_or(GetTimeSinceCreated());
    curveTemplate.Mode = interpolation;
    curveTemplate.Curve = points;

    SetOverrideCurve(scaleCurveAt, curveTemplate);
}

void AreaTrigger::ClearOverrideCurve(uint16 scaleCurveAt)
{
    SetOverrideCurve(scaleCurveAt, {});
}

void AreaTrigger::SetOverrideCurve(uint16 scaleCurveAt, Optional<OverrideCurveData> const& curve)
{
    if (!curve)
    {
        SetUInt32Value(scaleCurveAt + OVERRIDE_ACTIVE_OFFSET, false);
        return;
    }

    SetUInt32Value(scaleCurveAt + OVERRIDE_ACTIVE_OFFSET, true);
    SetUInt32Value(scaleCurveAt + START_TIME_OFFSET, curve->StartTimeOffset);

    // ParameterCurve packing information
    // (not_using_points & 1) | ((interpolation_mode & 0x7) << 1) | ((first_point_offset & 0xFFFFF) << 4) | ((point_count & 0xFF) << 24)
    //   if not_using_points is set then the entire field is simply read as a float (ignoring that lowest bit)

    if (float const* simpleFloat = std::get_if<float>(&curve->Curve))
    {
        uint32 packedCurve = advstd::bit_cast<uint32>(*simpleFloat);
        packedCurve |= 1;

        SetUInt32Value(scaleCurveAt + PARAMETER_CURVE_OFFSET, packedCurve);
        SetFloatValue(scaleCurveAt + POINT1_X_OFFSET, 0);
        SetFloatValue(scaleCurveAt + POINT1_Y_OFFSET, 0);
        SetFloatValue(scaleCurveAt + POINT2_X_OFFSET, 0);
        SetFloatValue(scaleCurveAt + POINT2_Y_OFFSET, 0);
    }
    else if (OverrideCurveData::Points const* curvePoints = std::get_if<OverrideCurveData::Points>(&curve->Curve))
    {
        CurveInterpolationMode mode = curve->Mode;
        if ((*curvePoints)[1].X < (*curvePoints)[0].X)
            mode = CurveInterpolationMode::Constant;

        switch (mode)
        {
            case CurveInterpolationMode::CatmullRom:
                // catmullrom requires at least 4 points, impossible here
                mode = CurveInterpolationMode::Cosine;
                break;
            case CurveInterpolationMode::Bezier3:
            case CurveInterpolationMode::Bezier4:
            case CurveInterpolationMode::Bezier:
                // bezier requires more than 2 points, impossible here
                mode = CurveInterpolationMode::Linear;
                break;
            default:
                break;
        }

        uint32 pointCount = 2;
        if (mode == CurveInterpolationMode::Constant)
            pointCount = 1;

        uint32 packedCurve = (uint32(mode) << 1) | (pointCount << 24);
        SetUInt32Value(scaleCurveAt + PARAMETER_CURVE_OFFSET, packedCurve);

        for (std::size_t i = 0; i < curvePoints->size(); ++i)
        {
            SetFloatValue(scaleCurveAt + POINT1_X_OFFSET + i * 2, (*curvePoints)[i].X);
            SetFloatValue(scaleCurveAt + POINT1_Y_OFFSET + i * 2, (*curvePoints)[i].Y);
        }
    }
}

void AreaTrigger::UpdateTargetList()
{
    std::vector<Unit*> targetList;

    std::visit([&]<typename ShapeType>(ShapeType const& shape)
    {
        if constexpr (std::is_same_v<ShapeType, AreaTriggerShapeInfo::Sphere>)
            this->SearchUnitInSphere(shape, targetList);
        else if constexpr (std::is_same_v<ShapeType, AreaTriggerShapeInfo::Box>)
            this->SearchUnitInBox(shape, targetList);
        else if constexpr (std::is_same_v<ShapeType, AreaTriggerShapeInfo::Polygon>)
            this->SearchUnitInPolygon(shape, targetList);
        else if constexpr (std::is_same_v<ShapeType, AreaTriggerShapeInfo::Cylinder>)
            this->SearchUnitInCylinder(shape, targetList);
        else if constexpr (std::is_same_v<ShapeType, AreaTriggerShapeInfo::Disk>)
            this->SearchUnitInDisk(shape, targetList);
        else if constexpr (std::is_same_v<ShapeType, AreaTriggerShapeInfo::BoundedPlane>)
            this->SearchUnitInBoundedPlane(shape, targetList);
    }, GetShape().Data);

    if (GetTemplate())
    {
        ConditionContainer const* conditions = sConditionMgr->GetConditionsForAreaTrigger(GetTemplate()->Id.Id, GetTemplate()->Id.IsCustom);
        Trinity::Containers::EraseIf(targetList, [this, conditions](Unit const* target)
        {
            if (GetCasterGuid() == target->GetGUID())
            {
                if (HasActionSetFlag(AreaTriggerActionSetFlag::NotTriggeredbyCaster))
                    return true;
            }
            else
            {
                if (HasActionSetFlag(AreaTriggerActionSetFlag::OnlyTriggeredByCaster))
                    return true;

                if (HasActionSetFlag(AreaTriggerActionSetFlag::CreatorsPartyOnly))
                {
                    Unit* caster = GetCaster();
                    if (!caster)
                        return true;

                    if (!caster->IsInRaidWith(target))
                        return true;
                }
            }

            if (Player const* player = target->ToPlayer())
            {
                switch (player->getDeathState())
                {
                    case DEAD:
                        if (!HasActionSetFlag(AreaTriggerActionSetFlag::AllowWhileGhost))
                            return true;
                        break;
                    case CORPSE:
                        if (!HasActionSetFlag(AreaTriggerActionSetFlag::AllowWhileDead))
                            return true;
                        break;
                    default:
                        break;
                }
            }

            if (!HasActionSetFlag(AreaTriggerActionSetFlag::CanAffectUninteractible) && target->IsUninteractible())
                return true;

            if (conditions)
                return !sConditionMgr->IsObjectMeetToConditions(target, *conditions);

            return false;
        });
    }

    HandleUnitEnterExit(targetList);
}

void AreaTrigger::SearchUnits(std::vector<Unit*>& targetList, float radius, bool check3D)
{
    Trinity::AnyUnitInObjectRangeCheck check(this, radius, check3D, false);
    if (IsStaticSpawn())
    {
        Trinity::PlayerListSearcher<Trinity::AnyUnitInObjectRangeCheck> searcher(this, targetList, check);
        Cell::VisitWorldObjects(this, searcher, GetMaxSearchRadius());
    }
    else
    {
        Trinity::UnitListSearcher<Trinity::AnyUnitInObjectRangeCheck> searcher(this, targetList, check);
        Cell::VisitAllObjects(this, searcher, GetMaxSearchRadius());
    }
}

void AreaTrigger::SearchUnitInSphere(AreaTriggerShapeInfo::Sphere const& sphere, std::vector<Unit*>& targetList)
{
    float progress = GetShapeProgress();
    if (_areaTriggerCreateProperties->MorphCurveId)
        progress = sDB2Manager.GetCurveValueAt(_areaTriggerCreateProperties->MorphCurveId, progress);

    float scale = CalcCurrentScale();
    float radius = G3D::lerp(sphere.Radius, sphere.RadiusTarget, progress) * scale;

    SearchUnits(targetList, radius, true);

    Trinity::Containers::EraseIf(targetList, [this, radius](Unit const* unit) -> bool
    {
        return !unit->IsWithinDist(this, radius);
    });
}

void AreaTrigger::SearchUnitInBox(AreaTriggerShapeInfo::Box const& box, std::vector<Unit*>& targetList)
{
    float progress = GetShapeProgress();
    if (_areaTriggerCreateProperties->MorphCurveId)
        progress = sDB2Manager.GetCurveValueAt(_areaTriggerCreateProperties->MorphCurveId, progress);

    float scale = CalcCurrentScale();
    float extentsX = G3D::lerp(box.Extents.Pos.GetPositionX(), box.ExtentsTarget.Pos.GetPositionX(), progress) * scale;
    float extentsY = G3D::lerp(box.Extents.Pos.GetPositionY(), box.ExtentsTarget.Pos.GetPositionY(), progress) * scale;
    float extentsZ = G3D::lerp(box.Extents.Pos.GetPositionZ(), box.ExtentsTarget.Pos.GetPositionZ(), progress) * scale;
    float radius = std::sqrt(extentsX * extentsX + extentsY * extentsY + extentsZ * extentsZ);

    SearchUnits(targetList, radius, false);

    if (targetList.empty())
        return;

    G3D::Box rotatedBox = G3D::CoordinateFrame(G3D::Quat(_rotation.x, _rotation.y, _rotation.z, _rotation.w), PositionToVector3(GetPosition()))
        .toWorldSpace(G3D::AABox({ -extentsX, -extentsY, -extentsZ }, { extentsX, extentsY, extentsZ }));

    Trinity::Containers::EraseIf(targetList, [&rotatedBox](Unit const* unit) -> bool
    {
        return !rotatedBox.contains(PositionToVector3(*unit));
    });

#ifdef TRINITY_DEBUG
    // DebugVisualizeShape
    if (Player* caster = Object::ToPlayer(GetCaster()); caster && caster->isDebugAreaTriggers)
        for (int32 corner = 0; corner < 8; ++corner)
            caster->SummonCreature(1, Vector3ToPosition(rotatedBox.corner(corner)), TEMPSUMMON_TIMED_DESPAWN, 50ms);
#endif
}

void AreaTrigger::SearchUnitInPolygon(AreaTriggerShapeInfo::Polygon const& polygon, std::vector<Unit*>& targetList)
{
    float progress = GetShapeProgress();
    if (_areaTriggerCreateProperties->MorphCurveId)
        progress = sDB2Manager.GetCurveValueAt(_areaTriggerCreateProperties->MorphCurveId, progress);

    float height = G3D::lerp(polygon.Height, polygon.HeightTarget, progress);
    float minZ = GetPositionZ() - height;
    float maxZ = GetPositionZ() + height;

    SearchUnits(targetList, GetMaxSearchRadius(), false);

    if (targetList.empty())
        return;

    Trinity::Containers::EraseIf(targetList, [this, minZ, maxZ](Unit const* unit) -> bool
    {
        return unit->GetPositionZ() < minZ
            || unit->GetPositionZ() > maxZ
            || !unit->IsInPolygon2D(*this, _polygonVertices);
    });

#ifdef TRINITY_DEBUG
    // DebugVisualizeShape
    if (Player* caster = Object::ToPlayer(GetCaster()); caster && caster->isDebugAreaTriggers)
    {
        for (Position const& vertex : _polygonVertices)
        {
            G3D::Vector3 pos = PositionToVector3(GetPosition()) + PositionToVector3(vertex);
            caster->SummonCreature(1, Vector3ToPosition(pos + G3D::Vector3(0, 0, -height)), TEMPSUMMON_TIMED_DESPAWN, 50ms);
            caster->SummonCreature(1, Vector3ToPosition(pos + G3D::Vector3(0, 0, +height)), TEMPSUMMON_TIMED_DESPAWN, 50ms);
        }
    }
#endif
}

void AreaTrigger::SearchUnitInCylinder(AreaTriggerShapeInfo::Cylinder const& cylinder, std::vector<Unit*>& targetList)
{
    float progress = GetShapeProgress();
    if (_areaTriggerCreateProperties->MorphCurveId)
        progress = sDB2Manager.GetCurveValueAt(_areaTriggerCreateProperties->MorphCurveId, progress);

    float scale = CalcCurrentScale();
    float radius = G3D::lerp(cylinder.Radius, cylinder.RadiusTarget, progress) * scale;
    float height = G3D::lerp(cylinder.Height, cylinder.HeightTarget, progress);


    float zOffset = G3D::lerp(cylinder.LocationZOffset, cylinder.LocationZOffsetTarget, progress) * scale;

    SearchUnits(targetList, std::sqrt(radius * radius + height * height), false);

    if (targetList.empty())
        return;

    G3D::Cylinder rotatedCylinder = G3D::CoordinateFrame(G3D::Quat(_rotation.x, _rotation.y, _rotation.z, _rotation.w), PositionToVector3(GetPosition()))
        .toWorldSpace(G3D::Cylinder(
            { 0.0f, 0.0f, 0.0f + zOffset },
            { 0.0f, 0.0f, 0.0f + zOffset + height },
            radius));

    Trinity::Containers::EraseIf(targetList, [&rotatedCylinder](Unit const* unit) -> bool
    {
        return !rotatedCylinder.contains(PositionToVector3(*unit));
    });

#ifdef TRINITY_DEBUG
    // DebugVisualizeShape
    if (Player* caster = Object::ToPlayer(GetCaster()); caster && caster->isDebugAreaTriggers)
        for (int32 end = 0; end < 2; ++end)
            caster->SummonCreature(1, Vector3ToPosition(rotatedCylinder.point(end)), TEMPSUMMON_TIMED_DESPAWN, 50ms);
#endif
}

void AreaTrigger::SearchUnitInDisk(AreaTriggerShapeInfo::Disk const& disk, std::vector<Unit*>& targetList)
{
    float progress = GetShapeProgress();
    if (_areaTriggerCreateProperties->MorphCurveId)
        progress = sDB2Manager.GetCurveValueAt(_areaTriggerCreateProperties->MorphCurveId, progress);

    float scale = CalcCurrentScale();
    float innerRadius = G3D::lerp(disk.InnerRadius, disk.InnerRadiusTarget, progress) * scale;
    float outerRadius = G3D::lerp(disk.OuterRadius, disk.OuterRadiusTarget, progress) * scale;
    float height = G3D::lerp(disk.Height, disk.HeightTarget, progress);

    float zOffset = G3D::lerp(disk.LocationZOffset, disk.LocationZOffsetTarget, progress) * scale;

    SearchUnits(targetList, std::sqrt(outerRadius * outerRadius + height * height), false);

    if (targetList.empty())
        return;

    G3D::Cylinder innerCylinder = G3D::CoordinateFrame(G3D::Quat(_rotation.x, _rotation.y, _rotation.z, _rotation.w), PositionToVector3(GetPosition()))
        .toWorldSpace(G3D::Cylinder(
            { 0.0f, 0.0f, 0.0f + zOffset },
            { 0.0f, 0.0f, 0.0f + zOffset + height },
            innerRadius));

    G3D::Cylinder outerCylinder(innerCylinder.point(0), innerCylinder.point(1), outerRadius);

    Trinity::Containers::EraseIf(targetList, [&innerCylinder, &outerCylinder](Unit const* unit) -> bool
    {
        G3D::Vector3 position = PositionToVector3(*unit);
        return innerCylinder.contains(position) || !outerCylinder.contains(position);
    });

#ifdef TRINITY_DEBUG
    // DebugVisualizeShape
    if (Player* caster = Object::ToPlayer(GetCaster()); caster && caster->isDebugAreaTriggers)
        for (int32 end = 0; end < 2; ++end)
            caster->SummonCreature(1, Vector3ToPosition(innerCylinder.point(end)), TEMPSUMMON_TIMED_DESPAWN, 50ms);
#endif
}

void AreaTrigger::SearchUnitInBoundedPlane(AreaTriggerShapeInfo::BoundedPlane const& boundedPlane, std::vector<Unit*>& targetList)
{
    float progress = GetShapeProgress();
    if (_areaTriggerCreateProperties->MorphCurveId)
        progress = sDB2Manager.GetCurveValueAt(_areaTriggerCreateProperties->MorphCurveId, progress);

    float scale = CalcCurrentScale();
    float extentsY = G3D::lerp(boundedPlane.ExtentsY, boundedPlane.ExtentsTargetY, progress) * scale;
    float extentsZ = G3D::lerp(boundedPlane.ExtentsZ, boundedPlane.ExtentsTargetZ, progress) * scale;
    float radius = std::sqrt(extentsY * extentsY + extentsZ * extentsZ);

    SearchUnits(targetList, radius, false);

    if (targetList.empty())
        return;

    G3D::CoordinateFrame coordinateFrame = G3D::CoordinateFrame(G3D::Quat(_rotation.x, _rotation.y, _rotation.z, _rotation.w), PositionToVector3(GetPosition()));

    G3D::Vector3 corners[4] =
    {
        coordinateFrame.pointToWorldSpace(G3D::Vector3(0.0f, -extentsY, -extentsZ)),
        coordinateFrame.pointToWorldSpace(G3D::Vector3(0.0f,  extentsY, -extentsZ)),
        coordinateFrame.pointToWorldSpace(G3D::Vector3(0.0f, -extentsY,  extentsZ)),
        coordinateFrame.pointToWorldSpace(G3D::Vector3(0.0f,  extentsY,  extentsZ))
    };

    Trinity::Containers::EraseIf(targetList, [&corners](Unit const* unit) -> bool
    {
        G3D::Vector3 closestPoint = G3D::CollisionDetection::closestPointToRectangle(corners[0], corners[1], corners[2], corners[3], PositionToVector3(*unit));
        return !unit->IsInDist(closestPoint.x, closestPoint.y, closestPoint.z, unit->GetCombatReach());
    });

#ifdef TRINITY_DEBUG
    // DebugVisualizeShape
    if (Player* caster = Object::ToPlayer(GetCaster()); caster && caster->isDebugAreaTriggers)
        for (G3D::Vector3 const& corner : corners)
            caster->SummonCreature(1, Vector3ToPosition(corner), TEMPSUMMON_TIMED_DESPAWN, 50ms);
#endif
}

void AreaTrigger::HandleUnitEnterExit(std::span<Unit*> targetList, AreaTriggerExitReason exitMode)
{
    GuidUnorderedSet exitUnits(std::move(_insideUnits));

    std::vector<Unit*> enteringUnits;

    for (Unit* unit : targetList)
    {
        if (auto existingUnit = exitUnits.extract(unit->GetGUID()))
            _insideUnits.insert(std::move(existingUnit)); // unit was already in areatrigger
        else
            enteringUnits.push_back(unit);
    }

    std::ptrdiff_t enteringUnitsEnd = std::ssize(enteringUnits);
    if (GetCreateProperties()->MaxUnits)
        enteringUnitsEnd = std::min(*GetCreateProperties()->MaxUnits - std::ssize(_insideUnits), enteringUnitsEnd);

    for (std::ptrdiff_t i = 0; i < enteringUnitsEnd; ++i)
        _insideUnits.insert(enteringUnits[i]->GetGUID());

    // Handle after _insideUnits have been reinserted so we can use GetInsideUnits() in hooks
    for (std::ptrdiff_t i = 0; i < enteringUnitsEnd; ++i)
        HandleUnitEnter(enteringUnits[i]);

    for (ObjectGuid const& exitUnitGuid : exitUnits)
        if (Unit* leavingUnit = ObjectAccessor::GetUnit(*this, exitUnitGuid))
            HandleUnitExitInternal(leavingUnit, exitMode);

    UpdateHasPlayersFlag();

    if (IsStaticSpawn())
        setActive(!_insideUnits.empty());
}

void AreaTrigger::HandleUnitEnter(Unit* unit)
{
    if (Player* player = unit->ToPlayer())
    {
        if (player->isDebugAreaTriggers)
            ChatHandler(player->GetSession()).PSendSysMessage(LANG_DEBUG_AREATRIGGER_ENTITY_ENTERED, GetEntry(), IsCustom(), IsStaticSpawn(), _spawnId);

        player->UpdateQuestObjectiveProgress(QUEST_OBJECTIVE_AREA_TRIGGER_ENTER, GetEntry(), 1);

        if (GetTemplate()->ActionSetId)
            player->UpdateCriteria(CriteriaType::EnterAreaTriggerWithActionSet, GetTemplate()->ActionSetId);
    }

    DoActions(unit);

    _ai->OnUnitEnter(unit);

    // OnUnitEnter script can despawn this areatrigger or teleport player to a different map
    if (!IsInWorld() || !IsInMap(unit))
        return;

    // Register areatrigger in Unit after actions/scripts to allow them to determine
    // if the unit is in one or more areatriggers with the same id
    // without forcing every script to have additional logic excluding this areatrigger
    unit->EnterAreaTrigger(this);
}

void AreaTrigger::HandleUnitExitInternal(Unit* unit, AreaTriggerExitReason exitMode)
{
    bool canTriggerOnExit = exitMode != AreaTriggerExitReason::ByExpire || !HasActionSetFlag(AreaTriggerActionSetFlag::DontRunOnLeaveWhenExpiring);

    if (Player* player = unit->ToPlayer())
    {
        if (player->isDebugAreaTriggers)
            ChatHandler(player->GetSession()).PSendSysMessage(LANG_DEBUG_AREATRIGGER_ENTITY_LEFT, GetEntry(), IsCustom(), IsStaticSpawn(), _spawnId);

        if (canTriggerOnExit)
        {
            player->UpdateQuestObjectiveProgress(QUEST_OBJECTIVE_AREA_TRIGGER_EXIT, GetEntry(), 1);

            if (GetTemplate()->ActionSetId)
                player->UpdateCriteria(CriteriaType::LeaveAreaTriggerWithActionSet, GetTemplate()->ActionSetId);
        }
    }

    UndoActions(unit);

    // OnUnitExit script can teleport player to another map, causing it to attempt to exit the areatrigger again (from Unit::ExitAllAreaTriggers)
    unit->ExitAreaTrigger(this);

    if (canTriggerOnExit)
        _ai->OnUnitExit(unit, exitMode);
}

void AreaTrigger::HandleUnitExit(Unit* unit)
{
    _insideUnits.erase(unit->GetGUID());

    HandleUnitExitInternal(unit);

    UpdateHasPlayersFlag();
}

uint32 AreaTrigger::GetScriptId() const
{
    if (_spawnId)
    {
        if (AreaTriggerSpawn const* spawn = ASSERT_NOTNULL(sAreaTriggerDataStore->GetAreaTriggerSpawn(_spawnId)))
        {
            if (spawn->scriptId)
                return spawn->scriptId;
        }
    }

    if (AreaTriggerCreateProperties const* createProperties = GetCreateProperties())
        return createProperties->ScriptId;

    return 0;
}

Unit* AreaTrigger::GetCaster() const
{
    return ObjectAccessor::GetUnit(*this, GetCasterGuid());
}

Unit* AreaTrigger::GetTarget() const
{
    return ObjectAccessor::GetUnit(*this, _targetGuid);
}

uint32 AreaTrigger::GetFaction() const
{
    if (Unit const* caster = GetCaster())
        return caster->GetFaction();

    return 0;
}

float AreaTrigger::GetMaxSearchRadius() const
{
    return GetFloatValue(AREATRIGGER_BOUNDS_RADIUS_2D) * CalcCurrentScale();
}

void AreaTrigger::UpdatePolygonVertices()
{
    AreaTriggerCreateProperties const* createProperties = GetCreateProperties();
    auto shape = std::get<AreaTriggerShapeInfo::Polygon>(GetShape().Data);

    // No need to recalculate, orientation didn't change
    if (_verticesUpdatePreviousRotation == _rotation && shape.PolygonVerticesTarget.empty())
        return;

    _polygonVertices.assign(shape.PolygonVertices.begin(), shape.PolygonVertices.end());
    if (!shape.PolygonVerticesTarget.empty())
    {
        float progress = GetShapeProgress();
        if (createProperties->MorphCurveId)
            progress = sDB2Manager.GetCurveValueAt(createProperties->MorphCurveId, progress);

        for (std::size_t i = 0; i < _polygonVertices.size(); ++i)
        {
            Position& vertex = _polygonVertices[i];
            Position const& vertexTarget = shape.PolygonVerticesTarget[i].Pos;

            vertex.m_positionX = G3D::lerp(vertex.GetPositionX(), vertexTarget.GetPositionX(), progress);
            vertex.m_positionY = G3D::lerp(vertex.GetPositionY(), vertexTarget.GetPositionY(), progress);
        }
    }

    G3D::Matrix3 rotationMatrix(G3D::Quat(_rotation.x, _rotation.y, _rotation.z, _rotation.w));

    // This is needed to rotate the vertices, following orientation
    for (Position& vertice : _polygonVertices)
    {
        G3D::Vector3 transformed = rotationMatrix * PositionToVector3(vertice);
        vertice.Relocate(transformed.x, transformed.y);
    }

    _verticesUpdatePreviousRotation = _rotation;
}

void AreaTrigger::UpdateShape()
{
    if (_shape.IsPolygon())
        UpdatePolygonVertices();
}

bool UnitFitToActionRequirement(Unit* unit, Unit* caster, AreaTriggerAction const& action)
{
    switch (action.TargetType)
    {
        case AREATRIGGER_ACTION_USER_FRIEND:
        {
            return caster->IsValidAssistTarget(unit, sSpellMgr->GetSpellInfo(action.Param, caster->GetMap()->GetDifficultyID()));
        }
        case AREATRIGGER_ACTION_USER_ENEMY:
        {
            return caster->IsValidAttackTarget(unit, sSpellMgr->GetSpellInfo(action.Param, caster->GetMap()->GetDifficultyID()));
        }
        case AREATRIGGER_ACTION_USER_RAID:
        {
            return caster->IsInRaidWith(unit);
        }
        case AREATRIGGER_ACTION_USER_PARTY:
        {
            return caster->IsInPartyWith(unit);
        }
        case AREATRIGGER_ACTION_USER_CASTER:
        {
            return unit->GetGUID() == caster->GetGUID();
        }
        case AREATRIGGER_ACTION_USER_ANY:
        default:
            break;
    }

    return true;
}

void AreaTrigger::DoActions(Unit* unit)
{
    Unit* caster = IsStaticSpawn() ? unit : GetCaster();

    if (caster && GetTemplate())
    {
        for (AreaTriggerAction const& action : GetTemplate()->Actions)
        {
            if (IsStaticSpawn() || UnitFitToActionRequirement(unit, caster, action))
            {
                switch (action.ActionType)
                {
                    case AREATRIGGER_ACTION_CAST:
                        caster->CastSpell(unit, action.Param, CastSpellExtraArgs(TRIGGERED_FULL_MASK)
                            .SetOriginalCastId(GetGuidValue(AREATRIGGER_CREATING_EFFECT_GUID).IsCast() ? GetGuidValue(AREATRIGGER_CREATING_EFFECT_GUID) : ObjectGuid::Empty));
                        break;
                    case AREATRIGGER_ACTION_ADDAURA:
                        caster->AddAura(action.Param, unit);
                        break;
                    case AREATRIGGER_ACTION_TELEPORT:
                    {
                        if (WorldSafeLocsEntry const* safeLoc = sDB2Manager.GetWorldSafeLoc(action.Param))
                        {
                            if (Player* player = caster->ToPlayer())
                            {
                                if (player->GetMapId() != safeLoc->MapID)
                                {
                                    if (WorldSafeLocsEntry const* instanceEntrance = player->GetInstanceEntrance(safeLoc->MapID))
                                        safeLoc = instanceEntrance;
                                }
                                WorldLocation loc(safeLoc->MapID, safeLoc->GetPositionX(), safeLoc->GetPositionY(), safeLoc->GetPositionZ(), safeLoc->GetOrientation());
                                player->TeleportTo(loc);
                            }
                        }
                        break;
                    }
                    case AREATRIGGER_ACTION_TAVERN:
                        if (Player* player = caster->ToPlayer())
                        {
                            player->GetRestMgr().SetInnTrigger(InnAreaTrigger{ .IsDBC = false });
                            player->GetRestMgr().SetRestFlag(REST_FLAG_IN_TAVERN);
                        }
                        break;
                    default:
                        break;
                }
            }
        }
    }
}

void AreaTrigger::UndoActions(Unit* unit)
{
    if (GetTemplate())
    {
        for (AreaTriggerAction const& action : GetTemplate()->Actions)
        {
            switch (action.ActionType)
            {
                case AREATRIGGER_ACTION_CAST:
                    [[fallthrough]];
                case AREATRIGGER_ACTION_ADDAURA:
                    unit->RemoveAurasDueToSpell(action.Param, GetCasterGuid());
                    break;
                case AREATRIGGER_ACTION_TAVERN:
                    if (Player* player = unit->ToPlayer())
                        player->GetRestMgr().SetInnTrigger(std::nullopt);
                    break;
                default:
                    break;
            }
        }
    }
}

void AreaTrigger::UpdatePositionAndRotation()
{
    auto [movementUpdateResult, newPosition, newRotation] = CalculateWorldPositionAndRotation();

    if (HasAreaTriggerFlag(AreaTriggerFieldFlags::Attached))
        if (Unit* target = GetTarget())
            RelocateStationaryPosition(target->GetPosition());

    Position oldPosition = GetPosition();
    QuaternionData oldRotation = std::exchange(_rotation, { newRotation.x, newRotation.y, newRotation.z, newRotation.w });

    if (newPosition != oldPosition)
    {
        GetMap()->AreaTriggerRelocation(this, newPosition.GetPositionX(), newPosition.GetPositionY(), newPosition.GetPositionZ(), newPosition.GetOrientation());
    }
    else
    {
        SetOrientation(newPosition.GetOrientation());
        if (oldRotation != _rotation)
            UpdateShape();
    }

#ifdef TRINITY_DEBUG
    if (movementUpdateResult != MovementUpdateResult::None)
        DebugVisualizePosition();
#endif

    if (movementUpdateResult == MovementUpdateResult::Arrived)
    {
        if (!_reachedDestination)
            _ai->OnDestinationReached();

        _reachedDestination = true;
    }
}

AreaTrigger::MovementUpdateWorldResult AreaTrigger::CalculateWorldPositionAndRotation() const
{
    auto [status, localPosition, localRotation] = CalculateLocalPositionAndRotation();
    MovementUpdateWorldResult worldResult {
        .Status = status,
        .Position = Vector3ToPosition(localPosition),
        .Rotation = G3D::Quat::fromYPRAngles(localRotation.z, localRotation.y, localRotation.x)
    };

    if (HasAreaTriggerFlag(AreaTriggerFieldFlags::Attached))
    {
        if (Unit* target = GetTarget())
        {
            worldResult.Position = target->GetPositionWithOffset(worldResult.Position);

            if (!HasAreaTriggerFlag(AreaTriggerFieldFlags::AbsoluteOrientation))
                worldResult.Rotation = G3D::Quat::fromAxisAngleRotation(G3D::Vector3::unitZ(), target->GetOrientation()) * worldResult.Rotation;

            if (worldResult.Status == MovementUpdateResult::None)
                worldResult.Status = MovementUpdateResult::Moved;
        }
    }
    else if (TransportBase const* transport = GetTransport())
    {
        worldResult.Position = transport->GetPositionWithOffset(worldResult.Position);

        if (!HasAreaTriggerFlag(AreaTriggerFieldFlags::AbsoluteOrientation))
            worldResult.Rotation = G3D::Quat::fromAxisAngleRotation(G3D::Vector3::unitZ(), transport->GetTransportOrientation()) * worldResult.Rotation;
    }
    else
        worldResult.Position = GetMovementOrigin().GetPositionWithOffset(worldResult.Position);

    worldResult.Rotation.toYPRAngles(localRotation.z, localRotation.y, localRotation.x);
    worldResult.Position.SetOrientation(localRotation.z);

    return worldResult;
}




void AreaTrigger::InitSplineOffsets(std::vector<Position> const& offsets, Optional<float> overrideSpeed /*= {}*/, Optional<bool> speedIsTimeInSeconds /*= {}*/)
{
    float angleSin = std::sin(GetOrientation());
    float angleCos = std::cos(GetOrientation());

    // This is needed to rotate the spline, following caster orientation
    std::vector<G3D::Vector3> rotatedPoints;
    rotatedPoints.resize(offsets.size());
    for (std::size_t i = 0; i < offsets.size(); ++i)
    {
        Position const& offset = offsets[i];
        rotatedPoints[i].x = GetPositionX() + (offset.GetPositionX() * angleCos - offset.GetPositionY() * angleSin);
        rotatedPoints[i].y = GetPositionY() + (offset.GetPositionY() * angleCos + offset.GetPositionX() * angleSin);
        rotatedPoints[i].z = GetPositionZ();

        UpdateAllowedPositionZ(rotatedPoints[i].x, rotatedPoints[i].y, rotatedPoints[i].z);
        rotatedPoints[i].z += offset.GetPositionZ();
    }

    InitSplines(rotatedPoints, overrideSpeed, speedIsTimeInSeconds);
}

void AreaTrigger::InitSplines(std::vector<G3D::Vector3> const& splinePoints, Optional<float> overrideSpeed /*= {}*/, Optional<bool> speedIsTimeInSeconds /*= {}*/)
{
    if (splinePoints.size() < 2)
        return;

    _movementTime = GameTime::GetGameTimeMS();
    _spline = std::make_unique<::Movement::Spline<float>>();

    std::vector<G3D::Vector3> offsets(splinePoints.size());
    for (std::size_t i = 0; i < splinePoints.size(); ++i)
        offsets[i] = PositionToVector3(GetStationaryPosition().GetPositionOffsetTo(Vector3ToPosition(splinePoints[i])));

    _spline->init_spline(offsets.data(), offsets.size(), offsets.size() > 2 ? ::Movement::SplineBase::ModeCatmullrom : ::Movement::SplineBase::ModeLinear, _stationaryPosition.GetOrientation());
    _spline->initLengths();

    float speed = overrideSpeed.value_or(GetCreateProperties()->Speed);
    if (speed <= 0.0f)
        speed = 1.0f;

    uint32 timeToTarget = (speedIsTimeInSeconds.value_or(GetCreateProperties()->SpeedIsTime)
        ? speed
        : _spline->length() / speed) * static_cast<float>(IN_MILLISECONDS);

    if (!timeToTarget)
    {
        _spline.reset();
        return;
    }

    SetUInt32Value(AREATRIGGER_TIME_TO_TARGET, timeToTarget);

    SetAreaTriggerFlag(AreaTriggerFieldFlags::DynamicShape);

    if (IsInWorld())
    {
        if (_reachedDestination)
        {
            WorldPackets::AreaTrigger::AreaTriggerReShape reshape;
            reshape.TriggerGUID = GetGUID();
            SendMessageToSet(reshape.Write(), true);
        }

        WorldPackets::AreaTrigger::AreaTriggerReShape reshape;
        reshape.TriggerGUID = GetGUID();
        reshape.AreaTriggerSpline.emplace();
        reshape.AreaTriggerSpline->ElapsedTimeForMovement = GetElapsedTimeForMovement();
        reshape.AreaTriggerSpline->TimeToTarget = timeToTarget;
        for (G3D::Vector3 const& vec : splinePoints)
            reshape.AreaTriggerSpline->Points.emplace_back(vec.x, vec.y, vec.z);

        SendMessageToSet(reshape.Write(), true);
    }

    _reachedDestination = false;
}

uint32 AreaTrigger::GetElapsedTimeForMovement() const
{
    uint32 now = GameTime::GetGameTimeMS();
    if (now >= _movementTime)
        return now - _movementTime;
    return 0;
}

bool AreaTrigger::HasSplines() const
{
    return bool(_spline);
}

void AreaTrigger::InitOrbit(AreaTriggerOrbitInfo const& orbit, Optional<float> overrideSpeed /*= {}*/, Optional<bool> speedIsTimeInSeconds /*= {}*/)
{
    // Circular movement requires either a center position or an attached unit
    ASSERT(orbit.Center.has_value() || orbit.PathTarget.has_value());

    float speed = overrideSpeed.value_or(GetCreateProperties()->Speed);
    if (speed <= 0.0f)
        speed = 1.0f;

    uint32 timeToTarget = (speedIsTimeInSeconds.value_or(GetCreateProperties()->SpeedIsTime)
        ? speed
        : static_cast<uint32>(orbit.Radius * 2.0f * static_cast<float>(M_PI) / speed)) * static_cast<float>(IN_MILLISECONDS);

    if (!timeToTarget)
        return;

    SetUInt32Value(AREATRIGGER_TIME_TO_TARGET, timeToTarget);

    if (orbit.CanLoop)
        SetAreaTriggerFlag(AreaTriggerFieldFlags::CanLoop);
    else
        RemoveAreaTriggerFlag(AreaTriggerFieldFlags::CanLoop);

    SetAreaTriggerFlag(AreaTriggerFieldFlags::DynamicShape);

    _orbitInfo = orbit;

    Position center = orbit.Center.value_or(Position());
    if (orbit.Center)
        if (WorldObject const* attachedTo = ObjectAccessor::GetWorldObject(*this, m_movementInfo.transport.guid))
            center = attachedTo->GetPositionOffsetTo(*orbit.Center);

    _orbitInfo->TimeToTarget = timeToTarget;
    _orbitInfo->ElapsedTimeForMovement = 0;
    _orbitInfo->Center = center;

    if (IsInWorld())
    {
        WorldPackets::AreaTrigger::AreaTriggerReShape reshape;
        reshape.TriggerGUID = GetGUID();
        reshape.AreaTriggerOrbit = _orbitInfo;

        SendMessageToSet(reshape.Write(), true);
    }
}

AreaTrigger::MovementUpdateLocalResult AreaTrigger::CalculateLocalSplinePositionAndRotation() const
{
    float currentTimePercent = std::clamp(float(GetElapsedTimeForMovement()) / float(GetTimeToTarget()), 0.0f, 1.0f);
    bool reachedDestination = currentTimePercent >= 1.0f;

    if (_areaTriggerCreateProperties && _areaTriggerCreateProperties->MoveCurveId)
    {
        float progress = sDB2Manager.GetCurveValueAt(_areaTriggerCreateProperties->MoveCurveId, currentTimePercent);
        if (progress < 0.f || progress > 1.f)
        {
            AreaTriggerCreateProperties const* createProperties = GetCreateProperties();
            TC_LOG_ERROR("entities.areatrigger", "AreaTrigger (Id: {}, AreaTriggerCreatePropertiesId: (Id: {}, IsCustom: {})) has wrong progress ({}) caused by curve calculation (MoveCurveId: {})",
                GetEntry(), createProperties->Id.Id, uint32(createProperties->Id.IsCustom), progress, _areaTriggerCreateProperties->MoveCurveId);
        }
        else
            currentTimePercent = progress;
    }

    int32 lastPositionIndex = 0;
    float percentFromLastPoint = 0;
    _spline->computeIndex(currentTimePercent, lastPositionIndex, percentFromLastPoint);

    G3D::Vector3 currentPosition;
    _spline->evaluate_percent(lastPositionIndex, percentFromLastPoint, currentPosition);

    float orientation = 0.0f;
    if (_areaTriggerCreateProperties->FacingCurveId)
        orientation += sDB2Manager.GetCurveValueAt(_areaTriggerCreateProperties->FacingCurveId, GetShapeProgress());

    if (!HasAreaTriggerFlag(AreaTriggerFieldFlags::AbsoluteOrientation))
    {
        G3D::Vector3 derivative;
        _spline->evaluate_derivative(lastPositionIndex, percentFromLastPoint, derivative);
        if (derivative.x != 0.0f || derivative.y != 0.0f)
            orientation += std::atan2(derivative.y, derivative.x);
    }

    return {
        .Status = reachedDestination ? MovementUpdateResult::Arrived : MovementUpdateResult::Moved,
        .Position = currentPosition,
        .Rotation = G3D::Vector3(0.0f, 0.0f, orientation)
    };
}

AreaTrigger::MovementUpdateLocalResult AreaTrigger::CalculateLocalOrbitPositionAndRotation(AreaTriggerOrbitInfo const& orbit) const
{
    uint32 movementTime = GetElapsedTimeForMovement();
    uint32 timeToTarget = GetTimeToTarget();
    bool firstLoop = true;
    if (HasAreaTriggerFlag(AreaTriggerFieldFlags::CanLoop) && timeToTarget)
    {
        // remove ExtraTimeForBlending if not on first loop
        if (movementTime > timeToTarget)
        {
            movementTime = movementTime % timeToTarget;
            firstLoop = false;
        }
    }

    float pathProgress = float(movementTime) / float(timeToTarget);
    if (_areaTriggerCreateProperties->MoveCurveId)
        pathProgress = sDB2Manager.GetCurveValueAt(_areaTriggerCreateProperties->MoveCurveId, pathProgress);

    // We already made one circle and can't loop
    if (!HasAreaTriggerFlag(AreaTriggerFieldFlags::CanLoop))
        pathProgress = std::min(1.f, pathProgress);

    float radius = orbit.Radius;
    if (firstLoop && G3D::fuzzyNe(orbit.BlendFromRadius, radius))
    {
        float blendCurve = std::clamp((orbit.BlendFromRadius - radius) / radius, 1.0f, 4.0f);
        float blendProgress = std::clamp(std::abs(4.0f * pathProgress / blendCurve), 0.0f, 1.0f);
        radius = G3D::lerp(orbit.BlendFromRadius, radius, blendProgress);
    }

    float angle = 2.0f * float(M_PI) * pathProgress;

    // Adapt angle depending of circle direction
    if (!orbit.CounterClockwise)
        angle *= -1;

    angle += orbit.InitialAngle;

    G3D::Vector3 position =
    {
        radius * std::cos(angle),
        radius * std::sin(angle),
        orbit.ZOffset
    };

    float orientation = 0.0f;
    if (_areaTriggerCreateProperties->FacingCurveId)
        orientation = sDB2Manager.GetCurveValueAt(_areaTriggerCreateProperties->FacingCurveId, GetShapeProgress());

    if (!HasAreaTriggerFlag(AreaTriggerFieldFlags::AbsoluteOrientation))
    {
        orientation += angle;
        orientation += orbit.CounterClockwise ? float(M_PI_4) : -float(M_PI_4);
    }

    return {
        .Status = MovementUpdateResult::Moved,
        .Position = position,
        .Rotation = G3D::Vector3(0.0f, 0.0f, orientation)
    };
}

AreaTrigger::MovementUpdateLocalResult AreaTrigger::CalculateLocalStationaryPositionAndRotation() const
{
    float orientation = 0.0f;
    if (_areaTriggerCreateProperties->FacingCurveId)
        orientation = sDB2Manager.GetCurveValueAt(_areaTriggerCreateProperties->FacingCurveId, GetShapeProgress());

    if (!HasAreaTriggerFlag(AreaTriggerFieldFlags::AbsoluteOrientation))
        orientation += _stationaryPosition.GetOrientation();

    return {
        .Status = MovementUpdateResult::None,
        .Position = G3D::Vector3::zero(),
        .Rotation = G3D::Vector3(0.0f, 0.0f, orientation)
    };
}



void AreaTrigger::DebugVisualizePosition()
{
    if (Unit* caster = GetCaster())
        if (Player* player = caster->ToPlayer())
            if (player->isDebugAreaTriggers)
                player->SummonCreature(1, *this, TEMPSUMMON_TIMED_DESPAWN, 250ms);
}

void AreaTrigger::AI_Initialize()
{
    AI_Destroy();
    _ai.reset(FactorySelector::SelectAreaTriggerAI(this));
    _ai->OnInitialize();
}

void AreaTrigger::AI_Destroy()
{
    _ai.reset();
}

bool AreaTrigger::IsNeverVisibleFor(WorldObject const* seer, bool allowServersideObjects) const
{
    if (WorldObject::IsNeverVisibleFor(seer, allowServersideObjects))
        return true;

    if (IsServerSide() && !allowServersideObjects)
    {
        if (Player const* seerPlayer = seer->ToPlayer())
            return !seerPlayer->isDebugAreaTriggers;

        return true;
    }

    return false;
}
