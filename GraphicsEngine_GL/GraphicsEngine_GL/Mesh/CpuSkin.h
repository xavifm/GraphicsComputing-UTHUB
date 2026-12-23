#pragma once
#include <vector>
#include <cmath>
#include <algorithm>
#include <stdexcept>

namespace cpu_skin {
struct Vertex {
    float p[3] = {};
    float n[3] = {};
    float sum = 0;
};

template<class Matrix, class Vec>
void add(Vertex& v, const Matrix& t, const Vec& p, const Vec& n, float w)
{
    const auto& m=t.m;
    const float det=m[0][0]*(m[1][1]*m[2][2]-m[2][1]*m[1][2])
                   -m[1][0]*(m[0][1]*m[2][2]-m[2][1]*m[0][2])
                   +m[2][0]*(m[0][1]*m[1][2]-m[1][1]*m[0][2]);
    for(int r=0;r<3;++r) {
        v.p[r]+=w*(m[0][r]*p.x+m[1][r]*p.y+m[2][r]*p.z+m[3][r]);
        int a=(r+1)%3, b=(r+2)%3;
        if(std::abs(det)>1e-12f)
            v.n[r]+=w*((m[1][a]*m[2][b]-m[2][a]*m[1][b])*n.x+
                       (m[2][a]*m[0][b]-m[0][a]*m[2][b])*n.y+
                       (m[0][a]*m[1][b]-m[1][a]*m[0][b])*n.z)/det;
    }
    v.sum+=w;
}

template<class Source, class Matrix>
std::vector<Vertex> evaluate(const Source& src, const Matrix& node,
                             const std::vector<Matrix>& palette)
{
    if(palette.size()!=src.mNumBones) throw std::logic_error("Invalid bone count");
    std::vector<Vertex> result(src.mNumVertices);
    auto apply=[&](unsigned i, const Matrix& t, float w) {
        if(i>=result.size() || !std::isfinite(w) || w<=0) return;
        auto n=src.mVertices[i];
        if(src.HasNormals()) n=src.mNormals[i];
        else { n.x=n.z=0; n.y=1; }
        add(result[i],t,src.mVertices[i],n,w);
    };
    for(unsigned b=0;b<src.mNumBones;++b) {
        const auto matrix=node*palette[b];
        const auto& bone=*src.mBones[b];
        for(unsigned j=0;j<bone.mNumWeights;++j) {
            const auto& w=bone.mWeights[j];
            apply(w.mVertexId,matrix,w.mWeight);
        }
    }
    for(unsigned i=0;i<result.size();++i) {
        auto& v=result[i];
        if(v.sum==0) apply(i,node,1);
        for(float& x:v.p) x/=v.sum;
        float len=std::sqrt(v.n[0]*v.n[0]+v.n[1]*v.n[1]+v.n[2]*v.n[2]);
        if(len>0) for(float& x:v.n) x/=len;
        else v.n[1]=1;
    }
    return result;
}
}
