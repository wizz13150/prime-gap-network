#include "ui/vanity_estimate.h"
#include <cmath>
#include <iostream>
#include <stdexcept>
static void require(bool okay,const char* error){if(!okay)throw std::runtime_error(error);}
int main(){
 using namespace pgn::ui;
 require(vanityDifficulty(0,0,true)==1&&vanityDifficulty(0,0,false)==1,"An empty pattern is not instant");
 require(vanityDifficulty(1,0,false)==58&&vanityDifficulty(2,1,false)==58.*58*58,"Mainnet odds are not 58 per character");
 require(vanityDifficulty(1,0,true)==25&&vanityDifficulty(2,0,true)==25.*58&&vanityDifficulty(0,2,true)==58.*58,"Testnet first prefix character is not 1 in 25");
 require(vanityChance(0,3364)==0&&vanityChance(1e9,1)==1,"Chance bounds are wrong");
 require(std::abs(vanityChance(vanityTriesFor(0.5,3364),3364)-0.5)<1e-9,"Tries for 50% do not give 50%");
 require(std::abs(vanityTriesFor(0.5,1e12)-std::log(2.)*1e12)/1e12<1e-6,"Large odds lose precision");
 require(vanityCount(3364)=="3,364"&&vanityCount(4.3e17)=="4.3 × 10^17","Counts are not readable");
 require(vanityDuration(0.2)=="under a second"&&vanityDuration(12.4)=="12 s"&&vanityDuration(600)=="10 min"&&vanityDuration(5400)=="1.5 h"
  &&vanityDuration(86400*3)=="3 days"&&vanityDuration(86400*365.25*20)=="20 years"&&vanityDuration(1e13)=="thousands of years"&&vanityDuration(NAN)=="an unknown time",
  "Durations are not readable");
 require(vanityRate(1234567)=="1.23 Mkey/s"&&vanityRate(5400)=="5,400 key/s","Speeds are not readable");
 std::cout<<"PASS vanity estimates: odds per character, chance, tries for a chance, readable counts, durations and speeds\n";
}
