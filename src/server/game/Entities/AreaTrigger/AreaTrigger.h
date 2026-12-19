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

#ifndef TRINITYCORE_AREATRIGGER_H
#define TRINITYCORE_AREATRIGGER_H

#include "Object.h"
#include "GridObject.h"
#include "MapObject.h"
#include "QuaternionData.h"
#include "AreaTriggerTemplate.h"

class AuraEffect;
class AreaTriggerAI;
class SpellInfo;
class Unit;

namespace G3D
{
    class Vector2;
    class Vector3;
}
namespace Movement
{
    template<typename length_type>
    class Spline;
}

enum ScaleCurveOffset : uint16
{
    OVERRIDE_ACTIVE_OFFSET = 0,
    START_TIME_OFFSET = 1,
    PARAMETER_CURVE_OFFSET = 2,
    POINT1_X_OFFSET = 3,
    POINT1_Y_OFFSET = 4,
    POINT2_X_OFFSET = 5,
    POINT2_Y_OFFSET = 6
};

enum class AreaTriggerExitReason : uint8
{
    NotInside   = 0, // Unit leave areatrigger
    ByExpire    = 1  // On areatrigger despawn
};

class TC_GAME_API AreaTrigger final : public WorldObject, public GridObject<AreaTrigger>, public MapObject
{
    public:
        AreaTrigger();
        ~AreaTrigger();

        void AddToWorld() override;
        void RemoveFromWorld() override;

        void AI_Initialize();
        void AI_Destroy();

        AreaTriggerAI* AI() { return _ai.get(); }

        bool IsCustom() const { return _areaTriggerTemplate->Id.IsCustom; }
        bool IsServerSide() const { return _areaTriggerTemplate->Flags.HasFlag(AreaTriggerFlag::IsServerSide); }
        bool IsStaticSpawn() const { return _spawnId != 0; }
        bool HasActionSetFlag(AreaTriggerActionSetFlag flag) const { return _areaTriggerTemplate->ActionSetFlags.HasFlag(flag); }

        bool IsNeverVisibleFor(WorldObject const* seer, bool allowServersideObjects) const override;

        Position const& GetStationaryPosition() const override { return _stationaryPosition; }
        void RelocateStationaryPosition(Position const& pos) { _stationaryPosition.Relocate(pos); }
        void PlaySpellVisual(uint32 spellVisualId) const;

    private:
        bool Create(AreaTriggerCreatePropertiesId areaTriggerCreatePropertiesId, Map* map, Position const& pos, int32 duration, AreaTriggerSpawn const* spawnData = nullptr, Unit* caster = nullptr, Unit* target = nullptr, uint32 spellXSpellVisualId = 0, SpellInfo const* spellInfo = nullptr, Spell* spell = nullptr, AuraEffect const* aurEff = nullptr);

    public:
        static AreaTrigger* CreateAreaTrigger(AreaTriggerCreatePropertiesId areaTriggerCreatePropertiesId, Position const& pos, int32 duration, Unit* caster, Unit* target, uint32 spellVisual = 0, SpellInfo const* spellInfo = nullptr, Spell* spell = nullptr, AuraEffect const* aurEff = nullptr);
        static ObjectGuid CreateNewMovementForceId(Map* map, uint32 areaTriggerId);
        bool LoadFromDB(ObjectGuid::LowType spawnId, Map* map, bool addToMap, bool allowDuplicate);

        void Update(uint32 diff) override;
        void Remove();
        bool IsRemoved() const { return _isRemoved; }
        uint32 GetSpellId() const { return GetUInt32Value(AREATRIGGER_SPELL_ID); }
        uint32 GetSpellForVisuals() const { return GetUInt32Value(AREATRIGGER_SPELL_FOR_VISUALS); }
        void SetSpellForVisuals(uint32 spellId) { SetUInt32Value(AREATRIGGER_SPELL_FOR_VISUALS, spellId); }
        uint32 GetSpellXSpellVisualId() const { return GetUInt32Value(AREATRIGGER_SPELL_X_SPELL_VISUAL_ID); }
        void SetSpellXSpellVisualId(uint32 spellVisualId) { SetUInt32Value(AREATRIGGER_SPELL_X_SPELL_VISUAL_ID, spellVisualId); }
        AuraEffect const* GetAuraEffect() const { return _aurEff; }
        uint32 GetTimeSinceCreated() const;

        float CalcCurrentScale() const;
        void SetOverrideScaleCurve(float overrideScale);
        void SetOverrideScaleCurve(std::array<DBCPosition2D, 2> const& points, Optional<uint32> startTimeOffset = {}, CurveInterpolationMode interpolation = CurveInterpolationMode::Linear);
        void ClearOverrideScaleCurve();

        void SetExtraScaleCurve(float extraScale);
        void SetExtraScaleCurve(std::array<DBCPosition2D, 2> const& points, Optional<uint32> startTimeOffset = {}, CurveInterpolationMode interpolation = CurveInterpolationMode::Linear);
        void ClearExtraScaleCurve();

        uint32 GetTimeToTarget() const { return GetUInt32Value(AREATRIGGER_TIME_TO_TARGET); }
        void SetTimeToTarget(uint32 timeToTarget) { SetUInt32Value(AREATRIGGER_TIME_TO_TARGET, timeToTarget); }

        uint32 GetTimeToTargetScale() const { return GetUInt32Value(AREATRIGGER_TIME_TO_TARGET_SCALE); }
        void SetTimeToTargetScale(uint32 timeToTargetScale) { SetUInt32Value(AREATRIGGER_TIME_TO_TARGET_SCALE, timeToTargetScale); }

        uint32 GetTimeToTargetExtraScale() const { return GetUInt32Value(AREATRIGGER_TIME_TO_TARGET_EXTRA_SCALE); }
        void SetTimeToTargetExtraScale(uint32 timeToTargetExtraScale) { SetUInt32Value(AREATRIGGER_TIME_TO_TARGET_SCALE, timeToTargetExtraScale);  }

        void SetRollPitchYaw(float roll, float pitch, float yaw,
            Optional<float> targetRoll = {}, Optional<float> targetPitch = {}, Optional<float> targetYaw = {});
        void SetRollPitchYaw(TaggedPosition<Position::XYZ> const& rollPitchYaw,
            Optional<TaggedPosition<Position::XYZ>> const& targetRollPitchYaw = {});

        int32 GetDuration() const { return _duration; }
        int32 GetTotalDuration() const { return _totalDuration; }
        void SetDuration(int32 newDuration);
        void Delay(int32 delaytime) { SetDuration(GetDuration() - delaytime); }

        GuidUnorderedSet const& GetInsideUnits() const { return _insideUnits; }

        AreaTriggerCreateProperties const* GetCreateProperties() const { return _areaTriggerCreateProperties; }
        AreaTriggerTemplate const* GetTemplate() const { return _areaTriggerTemplate; }
        uint32 GetScriptId() const;

        ObjectGuid GetCreatorGUID() const override { return GetCasterGuid(); }
        ObjectGuid GetOwnerGUID() const override { return GetCasterGuid(); }
        ObjectGuid const& GetCasterGuid() const { return GetGuidValue(AREATRIGGER_CASTER); }
        Unit* GetCaster() const;
        Unit* GetTarget() const;

        uint32 GetFaction() const override;

        uint32 GetCreateTime() const { return _timeCreated; }
        AreaTriggerShapeInfo const& GetShape() const { return _shape; }
        float GetMaxSearchRadius() const;
        Position const& GetRollPitchYaw() const { return _rollPitchYaw; }
        Position const& GetTargetRollPitchYaw() const { return _targetRollPitchYaw; }
        void InitSplineOffsets(std::vector<Position> const& offsets, Optional<float> overrideSpeed = {}, Optional<bool> speedIsTimeInSeconds = {});
        void InitSplines(std::vector<G3D::Vector3> const& splinePoints, Optional<float> overrideSpeed = {}, Optional<bool> speedIsTimeInSeconds = {});
        bool HasSplines() const;
        ::Movement::Spline<float> const& GetSpline() const { return *_spline; }
        uint32 GetElapsedTimeForMovement() const;

        void InitOrbit(AreaTriggerOrbitInfo const& orbit, Optional<float> overrideSpeed = {}, Optional<bool> speedIsTimeInSeconds = {});
        bool HasOrbit() const { return _orbitInfo.has_value(); }
        Optional<AreaTriggerOrbitInfo> const& GetOrbit() const { return _orbitInfo; }


        void UpdateShape();

        void HandleUnitExit(Unit* unit);


    protected:
        void _UpdateDuration(int32 newDuration);

        float GetScaleProgress() const { return GetOverrideCurveProgress(AREATRIGGER_OVERRIDE_SCALE_CURVE, GetUInt32Value(AREATRIGGER_TIME_TO_TARGET_SCALE)); }
        float GetExtraScaleProgress() const { return GetOverrideCurveProgress(AREATRIGGER_EXTRA_SCALE_CURVE, GetUInt32Value(AREATRIGGER_TIME_TO_TARGET_EXTRA_SCALE)); }
        float GetShapeProgress() const { return GetOverrideCurveProgress(AREATRIGGER_OVERRIDE_SHAPE_CURVE, GetUInt32Value(AREATRIGGER_TIME_TO_TARGET)); }

        struct OverrideCurveData
        {
            uint32 StartTimeOffset = 0;
            CurveInterpolationMode Mode = CurveInterpolationMode::Linear;

            using Points = std::array<DBCPosition2D, 2>;
            std::variant<float, Points> Curve;
        };

        float GetOverrideCurveProgress(uint16 scaleCurveAt, uint32 timeTo) const;
        float GetOverrideCurveValueAtProgress(uint16 scaleCurveAt, float x) const;
        float GetOverrideCurveValue(uint16 scaleCurveAt, uint32 timeTo) const;
        void SetOverrideCurve(uint16 scaleCurveAt, float constantValue);
        void SetOverrideCurve(uint16 scaleCurveAt, std::array<DBCPosition2D, 2> const& points, Optional<uint32> startTimeOffset, CurveInterpolationMode interpolation);
        void ClearOverrideCurve(uint16 scaleCurveAt);
        void SetOverrideCurve(uint16 scaleCurveAt, Optional<OverrideCurveData> const& curve);

        void UpdateTargetList();
        void SearchUnits(std::vector<Unit*>& targetList, float radius, bool check3D);
        void SearchUnitInSphere(AreaTriggerShapeInfo::Sphere const& sphere, std::vector<Unit*>& targetList);
        void SearchUnitInBox(AreaTriggerShapeInfo::Box const& box, std::vector<Unit*>& targetList);
        void SearchUnitInPolygon(AreaTriggerShapeInfo::Polygon const& polygon, std::vector<Unit*>& targetList);
        void SearchUnitInCylinder(AreaTriggerShapeInfo::Cylinder const& cylinder, std::vector<Unit*>& targetList);
        void SearchUnitInDisk(AreaTriggerShapeInfo::Disk const& disk, std::vector<Unit*>& targetList);
        void SearchUnitInBoundedPlane(AreaTriggerShapeInfo::BoundedPlane const& boundedPlane, std::vector<Unit*>& targetList);
        void HandleUnitEnterExit(std::span<Unit*> targetList, AreaTriggerExitReason exitMode = AreaTriggerExitReason::NotInside);
        void HandleUnitEnter(Unit* unit);
        void HandleUnitExitInternal(Unit* unit, AreaTriggerExitReason exitMode = AreaTriggerExitReason::NotInside);

        void DoActions(Unit* unit);
        void UndoActions(Unit* unit);

        void UpdatePositionAndRotation();

        struct MovementUpdateWorldResult;
        MovementUpdateWorldResult CalculateWorldPositionAndRotation() const;

        struct MovementUpdateLocalResult;
        MovementUpdateLocalResult CalculateLocalPositionAndRotation() const;

        friend struct AreaTriggerPositionAndRotationCalcVisitor;
        MovementUpdateLocalResult CalculateLocalSplinePositionAndRotation() const;
        MovementUpdateLocalResult CalculateLocalOrbitPositionAndRotation(AreaTriggerOrbitInfo const& orbit) const;
        MovementUpdateLocalResult CalculateLocalStationaryPositionAndRotation() const;

        Position const& GetMovementOrigin() const;

        void UpdatePolygonVertices();

        void UpdateDynamicShapeFlag();
        void UpdateHasPlayersFlag();

        void DebugVisualizePosition(); // Debug purpose only

        ObjectGuid::LowType _spawnId;

        ObjectGuid _targetGuid;

        AuraEffect const* _aurEff;

        Position _stationaryPosition;
        QuaternionData _rotation;
        AreaTriggerShapeInfo _shape;
        int32 _duration;
        int32 _totalDuration;
        QuaternionData _verticesUpdatePreviousRotation;
        uint32 _timeCreated;
        float _verticesUpdatePreviousOrientation;
        bool _isRemoved;

        Position _rollPitchYaw;
        Position _targetRollPitchYaw;
        std::vector<Position> _polygonVertices;
        std::unique_ptr<::Movement::Spline<float>> _spline;

        bool _reachedDestination;
        int32 _lastSplineIndex;
        uint32 _movementTime;

        Optional<AreaTriggerOrbitInfo> _orbitInfo;

        AreaTriggerCreateProperties const* _areaTriggerCreateProperties;
        AreaTriggerTemplate const* _areaTriggerTemplate;
        GuidUnorderedSet _insideUnits;

        std::unique_ptr<AreaTriggerAI> _ai;
};

#endif