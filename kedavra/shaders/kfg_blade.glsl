// SPDX-License-Identifier: GPL-3.0-or-later
// Independent SDR surface reconstruction after spatial SR and optional Focus.
const vec3 blade709=vec3(.2126,.7152,.0722);
shared float bladeTile[144];

// SEP6/Focus calibration: 64 training crops, 32 validation crops.
float bladeFit(int bank, vec4 v0, vec4 v1, vec4 v2, vec4 v3, vec4 v4, vec4 v5) {
    switch(bank) {
    case 0: return dot(v0,vec4(-0.00183548,0.00155708,0.00645904,0.00346903))
        + dot(v1,vec4(-0.00446943,-0.00712477,0.00000329,0.04655490))
        + dot(v2,vec4(0.00245246,-0.01136039,0.02058618,0.02886574))
        + dot(v3,vec4(-0.03738716,0.05736984,-0.00178121,0.00018900))
        + dot(v4,vec4(-0.00883541,0.00080650,-0.00597201,-0.00669761))
        + dot(v5,vec4(0.00058092,0.03455663,0.00400241,-0.00997463));
    case 1: return dot(v0,vec4(0.00406901,-0.00160183,0.00114684,0.01445761))
        + dot(v1,vec4(-0.01098094,-0.00056113,0.00015017,0.04526176))
        + dot(v2,vec4(-0.00445957,-0.00452819,-0.00573673,0.05043718))
        + dot(v3,vec4(-0.01499613,0.04213493,0.00690695,-0.00460421))
        + dot(v4,vec4(-0.00992249,-0.00705122,-0.00099264,-0.00073312))
        + dot(v5,vec4(-0.00108713,0.02809193,0.01925305,-0.01818022));
    case 2: return dot(v0,vec4(-0.02336521,0.05594347,-0.06396209,0.05623134))
        + dot(v1,vec4(-0.02507846,-0.00657366,0.00169946,0.04492509))
        + dot(v2,vec4(-0.00313296,-0.00554047,0.04462500,0.00177617))
        + dot(v3,vec4(-0.00019835,0.04886897,0.00528418,-0.01065794))
        + dot(v4,vec4(-0.00416326,-0.00715038,0.00263066,-0.03315591))
        + dot(v5,vec4(0.06465727,-0.04191941,0.05731933,-0.03151853));
    case 3: return dot(v0,vec4(0.00423250,0.01141806,-0.03155656,0.01408511))
        + dot(v1,vec4(0.00127478,-0.00815719,-0.00664617,0.08923431))
        + dot(v2,vec4(-0.01349521,-0.00618945,0.01275287,0.03361093))
        + dot(v3,vec4(-0.02074240,0.03939429,0.00895927,-0.00862233))
        + dot(v4,vec4(0.00514425,-0.01162223,0.01148603,-0.01077425))
        + dot(v5,vec4(0.00358238,0.02839143,0.01064141,-0.01874166));
    case 4: return dot(v0,vec4(0.00990608,0.00765989,-0.03688839,0.02517820))
        + dot(v1,vec4(-0.00558465,-0.00147882,-0.00574353,0.08815461))
        + dot(v2,vec4(-0.01315013,-0.00359172,-0.00951394,0.05040695))
        + dot(v3,vec4(-0.00977213,0.03357233,0.00723730,0.00170466))
        + dot(v4,vec4(0.00460719,-0.00529815,0.00449125,0.00090343))
        + dot(v5,vec4(-0.00768410,0.02806464,0.01085713,-0.01719484));
    case 5: return dot(v0,vec4(-0.01172799,0.04450023,-0.07674864,0.04782112))
        + dot(v1,vec4(-0.01203214,-0.00521948,0.00168073,0.07453673))
        + dot(v2,vec4(-0.00094812,-0.00945895,0.04152641,-0.00819352))
        + dot(v3,vec4(-0.00451459,0.04547087,0.00995120,-0.00325806))
        + dot(v4,vec4(0.00624505,-0.00581430,0.00598996,-0.03550818))
        + dot(v5,vec4(0.06410892,-0.05374136,0.06221624,-0.03395474));
    case 6: return dot(v0,vec4(-0.02175346,-0.00021377,0.03537865,0.02104205))
        + dot(v1,vec4(-0.03869989,0.04078772,0.00433834,-0.00287473))
        + dot(v2,vec4(-0.03050273,0.06667211,-0.04452957,0.03165636))
        + dot(v3,vec4(-0.00480012,-0.03883620,0.05096123,-0.01080121))
        + dot(v4,vec4(-0.00180338,-0.01962607,0.06374919,-0.02694308))
        + dot(v5,vec4(0.00802237,0.03577469,0.01190162,-0.03444012));
    case 7: return dot(v0,vec4(-0.01567110,0.00535664,0.01134058,0.04427000))
        + dot(v1,vec4(-0.04066928,0.03773752,0.00741757,0.01295387))
        + dot(v2,vec4(-0.04140908,0.04775167,-0.04666852,0.02622433))
        + dot(v3,vec4(0.01762428,-0.01696977,0.03180980,0.02133577))
        + dot(v4,vec4(0.00435060,-0.03489806,0.04620586,-0.01008755))
        + dot(v5,vec4(-0.01102803,0.02984754,0.03196976,-0.03826334));
    case 8: return dot(v0,vec4(-0.02536341,0.03333082,-0.02234295,0.06276516))
        + dot(v1,vec4(-0.05763735,0.01770943,0.01014491,-0.00308858))
        + dot(v2,vec4(-0.00963042,0.05658822,0.00249367,-0.00580627))
        + dot(v3,vec4(-0.02688004,0.00608552,0.05539903,-0.02864094))
        + dot(v4,vec4(0.01061501,0.02315502,0.01114975,-0.06132703))
        + dot(v5,vec4(0.08942734,-0.05072306,0.04112743,-0.02728528));
    case 9: return dot(v0,vec4(0.00764774,0.00781578,0.01270626,0.00501704))
        + dot(v1,vec4(0.00675056,0.01069327,-0.00827258,0.13200382))
        + dot(v2,vec4(-0.01209163,0.01659523,-0.01456887,0.14205403))
        + dot(v3,vec4(0.11672599,-0.01211742,0.01428917,-0.01524329))
        + dot(v4,vec4(0.11162181,-0.02620731,0.02255618,0.00484396))
        + dot(v5,vec4(0.01396721,0.01477022,0.01571514,0.00070759));
    case 10: return dot(v0,vec4(0.01404135,0.00007188,0.01713822,0.00349244))
        + dot(v1,vec4(0.00791585,0.01024608,0.00099098,0.12524126))
        + dot(v2,vec4(-0.01316409,0.02026431,-0.03233115,0.17705056))
        + dot(v3,vec4(0.16656729,-0.03865052,0.01366000,-0.01059698))
        + dot(v4,vec4(0.10548838,-0.02685181,0.02506635,0.01235050))
        + dot(v5,vec4(0.00769544,0.01842261,0.01530638,0.00139799));
    case 11: return dot(v0,vec4(0.01323133,0.00450665,0.00970737,0.00340243))
        + dot(v1,vec4(0.01142020,0.00790666,0.00907586,0.11040401))
        + dot(v2,vec4(0.00275491,0.01098453,-0.04355468,0.22306646))
        + dot(v3,vec4(0.22395736,-0.04404618,0.01073826,0.00002750))
        + dot(v4,vec4(0.08418450,-0.00170573,0.01365906,0.01218834))
        + dot(v5,vec4(0.00803347,0.01702110,0.00492108,0.01016543));
    case 12: return dot(v0,vec4(0.01605423,0.00614079,-0.00991197,0.00592245))
        + dot(v1,vec4(0.01528551,0.00295964,-0.00250969,0.17442226))
        + dot(v2,vec4(-0.01341323,0.00942593,-0.00767721,0.13680064))
        + dot(v3,vec4(0.12047425,-0.00906902,0.01224134,-0.02395587))
        + dot(v4,vec4(0.15698124,-0.03603037,0.02285536,0.00598234))
        + dot(v5,vec4(0.02075558,-0.00987708,0.02383680,0.00027030));
    case 13: return dot(v0,vec4(0.02244076,0.00021427,-0.00468989,0.00215840))
        + dot(v1,vec4(0.01741181,0.00267943,0.00187050,0.16471511))
        + dot(v2,vec4(-0.00694142,0.00916511,-0.02474281,0.17600406))
        + dot(v3,vec4(0.15728179,-0.02672640,0.00585630,-0.01625071))
        + dot(v4,vec4(0.14904172,-0.02679258,0.01614728,0.01760526))
        + dot(v5,vec4(0.01053108,-0.00233222,0.01451462,0.00818325));
    case 14: return dot(v0,vec4(0.02506113,-0.00583347,-0.00065498,-0.00425191))
        + dot(v1,vec4(0.02139195,-0.00090931,0.01956310,0.13466173))
        + dot(v2,vec4(0.01751261,0.00162134,-0.03323886,0.20818784))
        + dot(v3,vec4(0.20976811,-0.03621710,0.00680516,0.00287855))
        + dot(v4,vec4(0.11299418,0.00084665,0.00837702,0.01631282))
        + dot(v5,vec4(0.00307543,0.00749720,0.00204177,0.01489144));
    case 15: return dot(v0,vec4(0.01352876,0.01138044,-0.01692619,0.01968222))
        + dot(v1,vec4(0.00677628,0.00022954,-0.00743442,0.19872140))
        + dot(v2,vec4(-0.02467767,0.01170170,-0.00491364,0.13691187))
        + dot(v3,vec4(0.11303990,-0.00306862,0.00832491,-0.01760193))
        + dot(v4,vec4(0.20166165,-0.01541854,0.01117945,0.00947381))
        + dot(v5,vec4(0.01673488,-0.01647702,0.00976121,0.01015872));
    case 16: return dot(v0,vec4(0.02125898,0.00499013,-0.01255032,0.01359790))
        + dot(v1,vec4(0.01263600,-0.00581426,0.00681953,0.18609858))
        + dot(v2,vec4(-0.01172140,0.00105168,-0.01049352,0.15162649))
        + dot(v3,vec4(0.14211927,-0.00793603,-0.00708322,0.00998071))
        + dot(v4,vec4(0.18682712,-0.00799866,0.00193567,0.02314330))
        + dot(v5,vec4(0.00101546,-0.00957095,0.01010417,0.01163534));
    case 17: return dot(v0,vec4(0.03043865,-0.01067159,-0.00372936,0.01059858))
        + dot(v1,vec4(0.00873900,-0.01901277,0.02974652,0.15523045))
        + dot(v2,vec4(0.00765845,0.00913627,-0.01805185,0.19934664))
        + dot(v3,vec4(0.18675170,-0.02412759,0.00182207,-0.00166693))
        + dot(v4,vec4(0.16578118,0.03596855,-0.01622746,0.01053272))
        + dot(v5,vec4(0.02343661,-0.01774263,-0.00887665,0.02773687));
    }
    return 0.;
}

void bladeStore() {
    ivec2 origin=ivec2(gl_WorkGroupID.xy)*8;
    ivec2 local=ivec2(gl_LocalInvocationID.xy), p=origin+local;
    int base=local.y*12+local.x;
    vec4 c=texelFetch(s_samplers[0], min(p,u_dstSize-1),0);
    bladeTile[base+26]=c.a<.999 ? -2. : dot(c.rgb,blade709);
    // 48 top/bottom samples and 32 side samples form the two-pixel halo.
    for(int k=int(gl_LocalInvocationIndex); k<80; k+=64) {
        ivec2 q = k<48 ? ivec2(k%12,k/12+(k>=24 ? 8 : 0)) :
            ivec2((k-48)%4+(((k-48)%4)>=2 ? 8 : 0),2+(k-48)/4);
        vec4 halo=texelFetch(s_samplers[0],clamp(origin+q-2,ivec2(0),u_dstSize-1),0);
        bladeTile[12*q.y+q.x]=halo.a<.999 ? -2. : dot(halo.rgb,blade709);
    }
    barrier();
    if(any(greaterThanEqual(p,u_dstSize))) return;
    float mid=bladeTile[base+26];
    ivec2 phase=p%5;
    int dx=phase.x>2 ? -1 : 1, dy=phase.y>2 ? -12 : 12;
    int corner=base+(dx<0 ? 4 : 0)+(dy<0 ? 48 : 0);
    vec4 v0=vec4(bladeTile[corner], bladeTile[corner+1*dx], bladeTile[corner+2*dx], bladeTile[corner+3*dx]) - mid;
    vec4 v1=vec4(bladeTile[corner+4*dx], bladeTile[corner+1*dy], bladeTile[corner+1*dx+1*dy], bladeTile[corner+2*dx+1*dy]) - mid;
    vec4 v2=vec4(bladeTile[corner+3*dx+1*dy], bladeTile[corner+4*dx+1*dy], bladeTile[corner+2*dy], bladeTile[corner+1*dx+2*dy]) - mid;
    vec4 v3=vec4(bladeTile[corner+3*dx+2*dy], bladeTile[corner+4*dx+2*dy], bladeTile[corner+3*dy], bladeTile[corner+1*dx+3*dy]) - mid;
    vec4 v4=vec4(bladeTile[corner+2*dx+3*dy], bladeTile[corner+3*dx+3*dy], bladeTile[corner+4*dx+3*dy], bladeTile[corner+4*dy]) - mid;
    vec4 v5=vec4(bladeTile[corner+1*dx+4*dy], bladeTile[corner+2*dx+4*dy], bladeTile[corner+3*dx+4*dy], bladeTile[corner+4*dx+4*dy]) - mid;
    vec4 low=min(min(v0,v1),min(v2,v3)), high=max(max(v0,v1),max(v2,v3));
    low=min(low,min(v4,v5)); high=max(high,max(v4,v5));
    float lowDelta=min(0.,min(min(low.x,low.y),min(low.z,low.w)));
    float highDelta=max(0.,max(max(high.x,high.y),max(high.z,high.w)));
    if(mid>=0. && mid+lowDelta>=-.00001) {
        float span=highDelta-lowDelta;
        // Focus attenuates fine noise. Without it, require a larger local span.
        float gate=(u_flags&2)!=0 ? smoothstep(.008,.045,span) : smoothstep(.045,.085,span);
        gate*=1.-smoothstep(.36,.65,span);
        if (gate==0.) { imageStore(dst,p,c); return; }
        float nearBand=-.25*(v1.w+v2.w+v3.x+v4.x);
        float correction;
        if((u_flags&1)!=0) {
            ivec2 index=min(phase,4-phase);
            int bank=index.x+3*index.y+((u_flags&2)!=0 ? 9 : 0);
            correction=bladeFit(bank,v0,v1,v2,v3,v4,v5)+.16*nearBand;
        } else {
            // No 5:4 lattice on this path. Enhance repeated ridges only.
            float cx=-.5*(v2.w+v3.x), cy=-.5*(v1.w+v4.x);
            float rx=sign(cx)*max(0.,min(abs(cx),min(sign(cx)*(v1.w-.5*(v1.z+v2.x)),sign(cx)*(v4.x-.5*(v3.w+v4.y)))));
            float ry=sign(cy)*max(0.,min(abs(cy),min(sign(cy)*(v2.w-.5*(v1.z+v3.w)),sign(cy)*(v3.x-.5*(v2.x+v4.y)))));
            correction=(rx*abs(rx)+ry*abs(ry))/(abs(rx)+abs(ry)+.002);
        }
        // A 5:4 fit can try to undo Focus. Keep Blade's existing 16%
        // near-band term and accept only reinforcing fit residuals, up to
        // another such term. Limit excursions on the already sharpened input.
        // On native surfaces keep the ridge estimator but veto opposite signs.
        if ((u_flags&2)!=0) {
            if ((u_flags&1)!=0) {
                float band=clamp(.16*nearBand,-.016,.016);
                correction=clamp(correction,min(band,2.*band),max(band,2.*band));
            } else {
                float limit=.5*nearBand;
                correction=clamp(correction,min(limit,0.),max(limit,0.));
            }
        }
        float delta=clamp(gate*correction,-.07,.07);
        c.rgb+=clamp(delta,-min(c.r,min(c.g,c.b)),1.-max(c.r,max(c.g,c.b)));
    }
    imageStore(dst,p,c);
}
