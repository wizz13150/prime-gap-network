// Unit test (Astra borne 10): exact and partial overlaps in TicketAtlasProjection::AddCovered.
#include <pgn/ticket_atlas_projection.h>
#include <cstdio>
using namespace pgn::core;
static int fails=0;
#define CHECK(c) do{if(!(c)){std::printf("ECHEC ligne %d : %s\n",__LINE__,#c);++fails;}}while(0)
static Integer passed(const TicketAtlasProjection& p){return p.Totals()[size_t(AtlasStage::Passed)].positions;}
int main(){
    {   // exact duplicate: counted once, no throw
        TicketAtlasProjection p(0,1000,8);
        CHECK(p.AddCovered(100,200,AtlasStage::Passed));
        CHECK(!p.AddCovered(100,200,AtlasStage::Passed));
        CHECK(p.AddCovered(300,400,AtlasStage::Passed));
        CHECK(p.OverlappingAssignments()==1&&passed(p)==200&&p.AllAssignments()==2);
    }
    {   // partial overlap: only the uncovered part is drawn
        TicketAtlasProjection p(0,1000,8);
        CHECK(p.AddCovered(100,200,AtlasStage::Passed));
        CHECK(p.AddCovered(150,260,AtlasStage::Passed));
        CHECK(p.OverlappingAssignments()==1&&passed(p)==160);
    }
    {   // contained copy adds nothing; the next range after it is still accepted
        TicketAtlasProjection p(0,1000,8);
        CHECK(p.AddCovered(100,300,AtlasStage::Passed));
        CHECK(!p.AddCovered(120,180,AtlasStage::Passed));
        CHECK(p.AddCovered(300,350,AtlasStage::Passed));
        CHECK(p.OverlappingAssignments()==1&&passed(p)==250);
    }
    {   // the old path still refuses disorder: Add itself is unchanged
        TicketAtlasProjection p(0,1000,8);bool threw=false;
        p.Add(100,200,AtlasStage::Passed);try{p.Add(150,260,AtlasStage::Passed);}catch(const std::invalid_argument&){threw=true;}
        CHECK(threw);
    }
    std::printf(fails?"ECHECS %d\n":"OK 4 cas\n",fails);return fails?1:0;
}
