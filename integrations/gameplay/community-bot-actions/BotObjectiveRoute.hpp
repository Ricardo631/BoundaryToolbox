#pragma once
#include "BotRoute.hpp"
#include <algorithm>
#include <array>
#include <optional>

namespace brt::objective {
using bot_route::Vec;
using bot_route::Plus;
using bot_route::Scale;
using bot_route::Dot;
inline float Distance(Vec a, Vec b) {
    const Vec d=Plus(a,Scale(b,-1));
    return std::sqrt(Dot(d,d));
}
// 搜索可通行的三维短段。跨采样保留搜索和完整折线路径，允许先远离目标再绕回入口。
struct Planner {
    struct Cell { int x{},y{},z{},parent{-1},steps{}; bool closed{}; };
    static constexpr int capacity=192;
    std::array<Cell,capacity> cells{};
    std::array<Vec,capacity> path{};
    int count{},remaining{},approachProbe{};
    Vec anchor{},destination{};
    float spacing=240;
    bool exhausted{};
    void Clear() { count=0; remaining=0; approachProbe=0; exhausted=false; }
    Vec Position(const Cell& c) const {return Plus(anchor,{spacing*c.x,spacing*c.y,spacing*c.z});}
    void Build(int i) {
        remaining=0;
        while(i>0){path[remaining++]=Position(cells[i]); i=cells[i].parent;}
        count=0;
    }
    template<class ClearSegment>
    std::optional<Vec> Next(Vec at, Vec goal, float grid, ClearSegment clear) {
        if(Distance(goal,destination)>110 || std::abs(grid-spacing)>1) Clear();
        destination=goal; spacing=grid;
        if(remaining){
            while(remaining && Distance(at,path[remaining-1])<=65) --remaining;
            if(remaining){
                if(clear(at,path[remaining-1])) return path[remaining-1];
                Clear();
            }
        }
        if(clear(at,goal)){Clear();return goal;}
        if(!count || Distance(at,anchor)>100){
            Clear(); anchor=at; cells[0]=Cell{}; count=1;
        }
        // 从据点朝外找开口。可见入口落在舱体另一侧时，短程网格搜索不必逐格绕整座舱室。
        constexpr Vec portalDirs[]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1},
            {1,1,0},{1,-1,0},{-1,1,0},{-1,-1,0},{1,0,1},{1,0,-1},{-1,0,1},{-1,0,-1},
            {0,1,1},{0,1,-1},{0,-1,1},{0,-1,-1}};
        constexpr float spans[]={650,1500,3200};
        for(int n=0;n<3 && approachProbe<54;++n){
            int probe=approachProbe++;
            Vec via=Plus(goal,Scale(bot_route::Unit(portalDirs[probe%18]),spans[probe/18]));
            if(Distance(via,at)>80 && clear(goal,via) && clear(at,via)){
                path[0]=via; remaining=1; count=0;return via;
            }
        }
        constexpr int steps[6][3]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
        // 每次最多扩展三个格点。轨迹查询由调用方按角色碰撞半径执行。
        for(int budget=0;budget<3;++budget){
            int nearest=-1; float best=1.e20f;
            for(int i=0;i<count;++i){
                if(cells[i].closed)continue;
                const float score=cells[i].steps*spacing*.65f+Distance(Position(cells[i]),goal);
                if(score<best){nearest=i;best=score;}
            }
            if(nearest<0 || count>capacity-6){
                int bestCell=0;
                for(int i=1;i<count;++i)if(Distance(Position(cells[i]),goal)<Distance(Position(cells[bestCell]),goal))bestCell=i;
                if(bestCell && Distance(Position(cells[bestCell]),goal)+spacing<Distance(anchor,goal)){
                    Build(bestCell);return path[remaining-1];
                }
                Clear();exhausted=true;return {};
            }
            Cell& c=cells[nearest];c.closed=true;
            const Vec p=Position(c);
            if(nearest && clear(p,goal)){Build(nearest);return path[remaining-1];}
            for(auto& s:steps){
                Cell n{c.x+s[0],c.y+s[1],c.z+s[2],nearest,c.steps+1,false};
                bool seen=false;
                for(int i=0;i<count;++i)if(cells[i].x==n.x && cells[i].y==n.y && cells[i].z==n.z){seen=true;break;}
                if(!seen && clear(p,Position(n))) cells[count++]=n;
            }
        }
        return {};
    }
};
}
