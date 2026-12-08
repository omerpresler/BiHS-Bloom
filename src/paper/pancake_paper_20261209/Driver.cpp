#include "PancakePuzzle.h"
#include "PancakeInstances.h"
#include "BiHSBloom.h"
#include "IDTHSwTrans.h"
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <stdexcept>
#include <vector>
#include <algorithm>

// Same portable glibc random sequence and shuffling as the archived report driver.
class GlibcRandom {
 std::vector<uint32_t> v;
 public:
 explicit GlibcRandom(uint32_t seed) {
  v.push_back(seed);
  for(int i=1;i<31;++i){int64_t x=(16807*static_cast<int64_t>(static_cast<int32_t>(v[i-1])))%2147483647; if(x<0)x+=2147483647;v.push_back(x);}
  for(int i=0;i<3;++i)v.push_back(v[i]);
  for(int i=34;i<344;++i)v.push_back(v[i-31]+v[i-3]);
 }
 uint32_t Next(){size_t i=v.size();v.push_back(v[i-31]+v[i-3]);return (v.back()>>1)&0x7fffffffU;}
};

template<int N> int run(int instance, int gap, const std::string &set, const std::string &arm,
                       bool f2f, size_t bytes, int optimum, const std::string &output) {
 using State=PancakePuzzleState<N>; using Env=PancakePuzzle<N>;
 State goal,start; Env env(gap); GlibcRandom random(2017218);
 if(set=="random"){
  for(int i=0;i<=instance;++i){start=goal;for(int j=0;j<N;++j)std::swap(start.puzzle[j],start.puzzle[j+random.Next()%(N-j)]);}
 } else if(set=="composition") {if(!GetPancakeInstance(start,instance))throw std::runtime_error("Missing composition instance");}
 else if(set=="fg2"){for(int i=0;i<N;++i)start.puzzle[i]=i^1;}
 else throw std::runtime_error("Unknown instance set");
 std::cout<<"endpoint="; for(int i=0;i<N;++i)std::cout<<(i?":":"")<<start.puzzle[i];std::cout<<std::endl;
 size_t bits=get_state_size(start), capacity=bytes*8/bits;
 std::string status="failed"; int length=-1; double seconds=0;
 uint64_t expanded=0,generated=0,forward=0,backward=0,extraction=0,buckets=0,peak=0;
 if(capacity==0 || (arm=="bloom" && (bytes<2 || (bytes-bytes/2)*8<bits))) status="budget_too_small";
 else try {
  if(arm=="bloom"){
   BiHSBloom<State,PancakePuzzleAction,Env> search(1,1,env);
   search.SetMemoryBudgetBytes(bytes);search.EnableIncreasingK();search.EnableOccupancyRecovery();
   search.EnableConvergenceFallback(20,8);
   search.SetUseFrontToFrontBound(f2f);search.SetUseConsistentErrorBound(true);
   auto begin=std::chrono::steady_clock::now();auto path=search.GetPath(start,goal);
   seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
   length=path.size();State check=start;for(auto a:path)env.ApplyAction(check,a);
   status=(check==goal && length==optimum)?"ok":"invalid_result";
   expanded=search.GetTotalNodesExpanded();generated=search.GetTotalNodesGenerated();
   auto &s=search.GetScanStats();forward=s.forwardBloomScans;backward=s.backwardBloomScans;extraction=s.ExtractionScans();
   buckets=search.GetFinalIterationBuckets();peak=search.GetPeakExactStoredStates();
   if(peak>search.GetExactStateCapacity())throw std::runtime_error("Exact capacity exceeded");
   std::ofstream conv(output+".convergence.csv");
   conv<<"depth,iteration,n_inserted,n_unique,bits_set,fill_ratio,k_hashes,materialized_total,type_index,type_count\n";
   for(const auto &s:search.GetIterStats())conv<<s.totalDepth<<','<<s.iteration<<','<<s.nInserted<<','<<s.nUnique<<','<<s.bitsSet<<','<<s.fillRatio<<','<<s.kHashes<<','<<s.materializedTotalStates<<','<<s.typeIndex<<','<<s.typeCount<<'\n';
  } else if(arm=="idths") {
   IDTHSwTrans<State,PancakePuzzleAction,false> search(f2f,true,true,1,false);
   search.SetStrictStorageLimit(true);std::cout<<"idths_use_hash=0\n";
   auto begin=std::chrono::steady_clock::now();bool solved=search.GetPath(&env,start,goal,capacity);
   seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
   length=solved?search.getPathLength():-1;status=solved?(length==optimum?"ok":"invalid_result"):"failed";
   expanded=search.GetNodesExpanded();generated=search.GetNodesGenerated();auto &s=search.GetScanStats();
   forward=s.forwardScans;backward=s.backwardScans;buckets=search.GetFinalIterationBuckets();peak=search.GetPeakStoredStates();
   if(peak>capacity)throw std::runtime_error("IDTHS capacity exceeded");
  } else throw std::runtime_error("Unknown arm");
 } catch(const std::bad_alloc &){status="oom";}
 std::ofstream out(output);
 out<<"status,time,solution_length,state_bits,memory_budget_bytes,capacity,expanded,generated,forward_scans,backward_scans,extraction_scans,buckets,peak_stored\n";
 out<<std::setprecision(17)<<status<<','<<seconds<<','<<length<<','<<bits<<','<<bytes<<','<<capacity<<','<<expanded<<','<<generated<<','<<forward<<','<<backward<<','<<extraction<<','<<buckets<<','<<peak<<'\n';
 return status=="invalid_result"?2:0;
}
int main(int argc,char **argv){try{
 if(argc!=10)throw std::runtime_error("size instance gap set arm f2f bytes optimum output required");
 int n=std::stoi(argv[1]),i=std::stoi(argv[2]),g=std::stoi(argv[3]),f=std::stoi(argv[6]),o=std::stoi(argv[8]);size_t b=std::stoull(argv[7]);
 if(i<0||i>=100||g<0||g>3||(f!=0&&f!=1))throw std::runtime_error("Invalid configuration");
 #define RUN(N) return run<N>(i,g,argv[4],argv[5],f,b,o,argv[9])
 switch(n){case 12:RUN(12);case 14:RUN(14);case 16:RUN(16);case 20:RUN(20);default:throw std::runtime_error("Invalid size");}
}catch(const std::exception &e){std::cerr<<e.what()<<std::endl;return 2;}}
