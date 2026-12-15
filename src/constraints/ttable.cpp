#include "ttable.hpp"
#include "core/fail.hpp"

void CumulativeTT::post() {
   using namespace Factory;
   for (auto &v : _start)
      v->propagateOnBoundChange(this);
   if (_postMirror) {
      auto cp = _start[0]->getSolver();
      auto startMirror = Factory::intVarArray(cp, _start.size());
      int i = 0;
      for (auto &e : _end)
         startMirror[i++] = -e;
      cp->post(new CumulativeTT(startMirror,_duration,_demand,_capa,false),false);
   }
   _rects.resize(_start.size());
   _profile.build(_rects.data(),_rects.size());   // sizes the profile's storage once
   propagate();
}

void CumulativeTT::propagate()
{
   std::size_t nr = 0;
   for (auto i = 0u; i < _start.size(); i++) {
      const auto maxS = _start[i]->max();
      const auto minE = _end[i]->min();
      if (minE > maxS) // mandatory part
         _rects[nr++] = Profile::Rectangle(maxS, minE, _demand[i]);
   }
   _profile.build(_rects.data(),nr);
   const Profile* profile = &_profile;
   for (int i = 0u; i < profile->size(); i++)
      if (profile->get(i).getHeight() > _capa)
         failNow();
   for (auto i = 0u; i < _start.size(); i++) {
      if (!_start[i]->isBound()) {
         int j = profile->rectangleIndex(_start[i]->min());
         int t = _start[i]->min();
         while (j < profile->size() &&
                profile->get(j).getStart() < std::min(t + _duration[i], _start[i]->max())) {
            if (_capa - _demand[i] < profile->get(j).getHeight())
               t = std::min(profile->get(j).getEnd(), _start[i]->max());
            j++;
         }
         _start[i]->removeBelow(t);
      }
   }
}   

