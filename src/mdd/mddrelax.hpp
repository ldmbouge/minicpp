/*
 * mini-cp is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License  v3
 * as published by the Free Software Foundation.
 *
 * mini-cp is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY.
 * See the GNU Lesser General Public License  for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with mini-cp. If not, see http://www.gnu.org/licenses/lgpl-3.0.en.html
 *
 * Copyright (c)  2018. by Laurent Michel, Pierre Schaus, Pascal Van Hentenryck
 *
 * Contributions by Waldemar Cruz, Rebecca Gentzel, Willem Jan Van Hoeve
 */

#ifndef __MDDRELAX_H
#define __MDDRELAX_H

#include "mdd.hpp"
#include "core/trailable.hpp"
#include "mddnode.hpp"
#include "mdddelta.hpp"
#include "util/queue.hpp"
#include <map>
#include <set>
#include <tuple>
#include <random>

class MDDNodeSet {
   MDDNode**   _data;
   const short  _msz;
   short         _sz;
   bool       _stack;
public:
   MDDNodeSet() : _data(nullptr),_msz(0),_sz(0),_stack(false) {}
   MDDNodeSet(int sz) : _msz(sz),_sz(0),_stack(false) {
      _data = new MDDNode*[_msz];
   }
   MDDNodeSet(int sz,char* buf) : _msz(sz),_sz(0),_stack(true) {
      _data = reinterpret_cast<MDDNode**>(buf);
   }
   MDDNodeSet(MDDNodeSet&& other) : _msz(other._msz),_sz(other._sz),_stack(other._stack)
   {
      _data = other._data;
      other._data = nullptr;
   }
   ~MDDNodeSet() {
      if (!_stack && _data) delete[] _data;
   }
   bool member(MDDNode* p) const noexcept {
      for(int i=_sz-1;i>=0;i--) 
         if (_data[i] == p)
            return true;
      return false;
   }
   void insert(MDDNode* n) {
      if (!member(n)) {
         assert(_sz < _msz);
         _data[_sz++] = n;
      }
   }
   MDDNode* pop() noexcept {
      assert(_sz > 0);
      MDDNode* retVal = _data[--_sz];
      return retVal;
   }
   MDDNodeSet& operator=(const MDDNodeSet& other) {
      _sz = other._sz;
      memcpy(_data,other._data,sizeof(MDDNode*)*other._sz);
      return *this;
   }
   int size() const noexcept { return _sz;}  
   class iterator  { //: public std::iterator<std::input_iterator_tag,MDDNode*,long> {
      MDDNode** _data;
      long       _idx;
      iterator(MDDNode** d,long idx=0) : _data(d),_idx(idx) {}
   public:
      using iterator_category = std::input_iterator_tag;
      using value_type = MDDNode*;
      using difference_type = long;
      using pointer = MDDNode**;
      using reference = MDDNode*&;
      iterator& operator++()   { _idx = _idx + 1; return *this;}
      iterator operator++(int) { iterator retval = *this; ++(*this); return retval;}
      iterator& operator--()   { _idx = _idx - 1; return *this;}
      iterator operator--(int) { iterator retval = *this; --(*this); return retval;}
      bool operator==(iterator other) const {return _idx == other._idx;}
      bool operator!=(iterator other) const {return !(*this == other);}
      MDDNode*& operator*() const noexcept { return _data[_idx];}
      friend class MDDNodeSet;
   };
   auto begin() const noexcept { return iterator(_data,0);}
   auto end() const noexcept { return iterator(_data,_sz);}
   void unionWith(const MDDNodeSet& other) {
      for(auto n : other) {
         if (!member(n)) {
            assert(_sz < _msz);
            _data[_sz++] = n;
         }
      }
   }
};

struct MDDNodePtrOrder {
   bool operator()(const MDDNode* a,const MDDNode* b)  const noexcept {
      return a->getId() < b->getId();
   }
};


template <class op> class MDDQueue {
   CQueue<MDDNode*>* _queues;
   int _nbq;
   int _nbe;
   int _cl;
   int _init;
   enum Direction _dir;
public:
   MDDQueue(int nb) : _nbq(nb),_nbe(0),_cl(0) {
      _init = std::is_same<op,std::plus<int>>::value ? 0 : _nbq - 1;
      _dir  = std::is_same<op,std::plus<int>>::value ? Down : Up;
      _queues = new CQueue<MDDNode*>[_nbq];
   }
   ~MDDQueue()  { delete []_queues;}
   void clear() {
      assert(_nbe >= 0);
      if (_nbe > 0) {
         for(int i = 0;i < _nbq;i++)
            while (!_queues[i].empty())
               _queues[i].deQueue()->leaveQueue(_dir);
         _nbe = 0;
      }
   }
   void init() noexcept  { _cl = _init;}
   bool empty() const    { return _nbe == 0;}
   void retract(MDDNode* n) {
      assert(_nbe >= 1);
      assert(n->inQueue(_dir));
      auto& tc = _queues[n->getLayer()]; // queue to clear
      if (std::is_same<op,std::plus<int>>::value) {
         tc.retract(n->_fq);
         _nbe -= n->_fq != nullptr;
      } else {
         tc.retract(n->_bq);
         _nbe -= n->_bq != nullptr;
      }      
      n->leaveQueue(_dir);   
   }
   void enQueue(MDDNode* n) {
      assert(n->isActive());
      if (!n->inQueue(_dir)) {
         Location<MDDNode*>* lq = _queues[n->getLayer()].enQueue(n);
         assert(n->inQueue(_dir) == false);
         n->enterQueue(_dir);
         if (std::is_same<op,std::plus<int>>::value)
            n->_fq = lq;
         else n->_bq = lq;
         _nbe += 1;
      }
      assert(_nbe>=0);
   }
   MDDNode* deQueue() {
      op opName;
      MDDNode* rv = nullptr;
      do {
         while (_cl >= 0 && _cl < _nbq && _queues[_cl].empty())
            _cl = opName(_cl,1);
         if (_cl < 0 || _cl >= _nbq) {
            return nullptr;
         }
         rv = _queues[_cl].deQueue();
         if (rv)
            rv->leaveQueue(_dir);
         _nbe -= 1;
         assert(_nbe >= 0);
      } while (rv==nullptr || !rv->isActive());      
      return rv;
   }
};

using MDDFQueue = MDDQueue<std::plus<int>>;
using MDDBQueue = MDDQueue<std::minus<int>>;
class MDDSplitter;
class MDDSplitter2;

class MDDRelax : public MDD {
   const unsigned int _width;
   const int    _maxDistance;
   const int    _maxSplitIter;
   const bool _approxThenExact;
   const int _maxConstraintPriority;
   const bool _useRestricted;
   const bool _preComputeKeepKids;
   ::trail<unsigned> _lowest;
   std::mt19937 _rnG;
   std::uniform_real_distribution<double> _sampler;
   //std::vector<MDDState>  _refs;
   MDDIntSet*              _afp;
   MDDNode**               _src;
   MDDFQueue*              _fwd;
   MDDBQueue*              _bwd;
   Pool::Ptr              _pool;
   MDDDelta*         _deltaDown;
   MDDDelta*           _deltaUp;
   MDDDelta* _deltaCombinedDown;
   MDDDelta*   _deltaCombinedUp;
   int _domMin,_domMax;
   bool _restrictedIsExact;
   std::vector<TVec<MDDNode*>> restrictedLayers;
   // Working memory of splitNodeForConstraintPriority and splitNodeApprox. They run
   // during propagation and can fail (delState calls failNow(), which longjmps), so
   // locals owning memory would leak; these are emptied at the start of each call.
   std::vector<MDDState*>                          _candidateStates;    ///< candidate split states (splitNodeForConstraintPriority)
   std::vector<std::vector<MDDEdge::Ptr>>          _arcsPerCandidate;   ///< arcs of each candidate; the first _nbCandidates are in use
   int                                             _nbCandidates = 0;   ///< candidates in use in _arcsPerCandidate
   std::map<std::vector<int>,MDDState*>            _equivalenceClasses; ///< equivalence value -> state (splitNodeApprox)
   std::multimap<std::vector<int>,MDDEdge::Ptr>    _arcsPerClass;       ///< equivalence value -> its arcs (splitNodeApprox)
   std::vector<int>                                _equivalenceValue;   ///< equivalence value of the current arc (splitNodeApprox)
   //const MDDState& pickReference(int layer,int layerSize);
   void buildNextRestrictedLayer(unsigned int i);
   void splitRestrictedNode(MDDNode* n, int l, MDDSplitter& splitter);
   bool splitRestrictedLayers();
   void refreshRestrictedNode(MDDNode* n,int l);
   void delRestrictedState(MDDNode* node,int l);
   void makeRestrictedMDD();
   void checkGraph();
   void fullStateDown(MDDState& ms,MDDState& cs,int l);
   void incrStateDown(const MDDPropSet& out,MDDState& ms,MDDState& cs,MDDNode* n,int l);
   void fullStateUp(MDDState& ms,MDDState& cs,int l);
   void incrStateUp(const MDDPropSet& out,MDDState& ms,MDDState& cs,MDDNode* n,int l);
   bool fullStateCombined(MDDNode* n);
   void incrStateCombined(const MDDPropSet& out,MDDState& state,MDDNode* n);
   bool updateCombinedIncrDown(MDDNode* n);
   bool updateCombinedIncrUp(MDDNode* n);
   void aggregateValueSet(MDDNode* n);
   bool refreshNodeIncr(MDDNode* n,int l);
   bool trimVariable(int i);
   bool filterKids(MDDNode* n,int l);
   bool filterParents(MDDNode* n,int l);
   int splitNode(MDDNode* n,int l,MDDSplitter& splitter);
   int splitNodeForConstraintPriority(MDDNode* n,int l,MDDSplitter& splitter, int constraintPriority);
   int splitNodeApprox(MDDNode* n,int l,MDDSplitter& splitter, int constraintPriority);
   void splitLayers(bool approximate, int constraintPriority = 0); // delta is essentially an out argument. 
   int delState(MDDNode* state,int l); // return lowest layer where a deletion occurred.
   bool processNodeUp(MDDNode* n,int i); // i is the layer number
   void computeUp();
   void computeDown(int iter);
   void postUp();
   void removeArc(int outL,int inL,MDDEdge* arc) override;
   void refreshAll() override;
   //const MDDState& ref(int l) const noexcept { return _refs[l];}
public:
   using Ptr = handle_ptr<MDDRelax>;
   MDDRelax(CPSolver::Ptr cp,int width = 32,int maxDistance = std::numeric_limits<int>::max(),
            int maxSplitIter = 5,
            bool approxThenExact = true,
            int maxConstraintPriority = 0,
            bool useRestricted = false);
   void buildDiagram() override;
   void buildNextLayer(unsigned int i) override;
   void propagate() override;
   void trimLayer(unsigned int layer) override;
   void removeNode(MDDNode* node) override;
   int selectValueFor(var<int>::Ptr);
   void debugGraph() override;
   void debugRestrictedGraph();
   void saveRestrictedGraph();
};

namespace Factory {
  MDD* makeMDD(CPSolver::Ptr cp);
  MDDRelax::Ptr makeMDDRelax(CPSolver::Ptr cp,
                             int width = 32,
                             int maxDistance = std::numeric_limits<int>::max(),
                             int maxSplitIter = 5,
                             bool approxThenExact = true,
                             int maxConstraintPriority = 0);
};


#endif
