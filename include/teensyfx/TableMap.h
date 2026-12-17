// SPDX-License-Identifier: GPL-3.0-or-later
// Where each table event happens on the playfield: links switch / solenoid / lamp / DOF (E) numbers to
// table elements by reading the table script, the way tables wire them:
//   Sub LeftSlingShot_Slingshot : vpmTimer.PulseSw 51 : DOF 103, DOFPulse   -> W51, E103 at LeftSlingShot
//   Controller.Switch(36) = 1 in Sub sw36_Hit, elements named sw36 / l23     -> W36, L23
//   bsL.InitSaucer sw36, 36 ; dtL.InitDrop Array(sw1, sw2), Array(1, 2)     -> ball stacks, drop targets
//   SolCallback(17) = "vpmFlasher f17," / = "SolKicker" (elements in the sub) -> S17
//   Set Lights(23) = l23 ; vpmMapLights (lamp number in the light's TimerInterval) -> L23
#pragma once

#include "teensyfx/Events.h"
#include "teensyfx/VpxTable.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace teensyfx {

struct TablePoint
{
   float x = 0.5f, y = 0.5f; // playfield, 0..1: x left to right, y back (0) to front (1)
   std::vector<std::string> elements;
   bool hasColor = false;    // the color of its lights / flashers (LED friendly), when they have one
   Color color;
};

class TableMap
{
public:
   void Build(const VpxTable& table);
   [[nodiscard]] const TablePoint* Find(EventKey key) const;
   [[nodiscard]] const std::unordered_map<EventKey, TablePoint>& Points() const { return m_points; }
   [[nodiscard]] bool Empty() const { return m_points.empty(); }

private:
   struct Acc { float sx = 0, sy = 0; int n = 0; std::vector<std::string> elements; Color color; int colors = 0; };
   void Add(char type, int number, const VpxTable& table, const VpxItem& item);
   std::unordered_map<EventKey, Acc> m_acc;
   std::unordered_map<EventKey, TablePoint> m_points;
};

} // namespace teensyfx
