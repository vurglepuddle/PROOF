// SPDX-License-Identifier: GPL-2.0-or-later
#include "geometry-reference.h"
#include <algorithm>
#include <stdexcept>

namespace GKTest::Ref {
namespace {
using Poly = std::vector<Q>; // ascending powers
P operator-(P a,P b) { return {a.x-b.x,a.y-b.y}; }
Q dot(P a,P b) { return a.x*b.x+a.y*b.y; }
Q det(P a,P b) { return a.x*b.y-a.y*b.x; }
void trim(Poly &a) { while (!a.empty() && !a.back()) a.pop_back(); }
Poly add(Poly a, Poly const &b, Q scale=1)
{
    a.resize(std::max(a.size(),b.size()));
    for (size_t i=0;i<b.size();++i) a[i]+=scale*b[i];
    trim(a);
    return a;
}
Poly mul(Poly const &a, Poly const &b)
{
    Poly c(a.size()+b.size());
    for (size_t i=0;i<a.size();++i) for (size_t j=0;j<b.size();++j) c[i+j]+=a[i]*b[j];
    trim(c);
    return c;
}
Poly derivative(Poly const &a)
{
    Poly b;
    for (size_t i=1;i<a.size();++i) b.push_back(i*a[i]);
    return b;
}
Q at(Poly const &p, Q t)
{
    Q v=0;
    for (auto i=p.rbegin();i!=p.rend();++i) v=v*t+*i;
    return v;
}
Poly power(Controls const &p,bool y)
{
    if (p.size()<2 || p.size()>4) throw std::invalid_argument("reference degree");
    // Expand Bernstein terms directly in the power basis.
    Poly out;
    int coefficient=1;
    for (size_t i=0;i<p.size();++i) {
        Poly term(i+1);
        term[i]=coefficient*(y?p[i].y:p[i].x);
        for (size_t j=i+1;j<p.size();++j) term=mul(term,{1,-1});
        out=add(out,term);
        coefficient=coefficient*int(p.size()-i-1)/int(i+1);
    }
    return out;
}
Poly remainder(Poly a,Poly const &b)
{
    while (a.size()>=b.size()) {
        Q q=a.back()/b.back();
        for (size_t j=0;j<b.size();++j) a[j+a.size()-b.size()]-=q*b[j];
        trim(a);
    }
    return a;
}
// Divide out endpoint roots. Nonzero input only.
void interior(Poly &p)
{
    while (!p.front()) p.erase(p.begin());
    while (!at(p,1)) {
        for (size_t i=p.size()-1;i>0;--i) p[i-1]+=p[i];
        p.erase(p.begin());
    }
}
// Sturm-Tarski. The Cauchy index of h' * f / h sums sign(f) once per
// distinct root of h, including even multiplicities. Endpoints were removed.
int query(Poly h, Poly const &f)
{
    Poly b=remainder(mul(derivative(h),f),h);
    int last[2]={}, changes[2]={};
    while (!h.empty()) {
        for (int i:{0,1}) {
            Q x=at(h,i);
            if (!x) continue;
            int sign=x>0?1:-1;
            changes[i]+=last[i]==-sign;
            last[i]=sign;
        }
        if (b.empty()) break;
        Poly r=remainder(h,b);
        for (auto &v:r) v=-v;
        h=std::move(b);
        b=std::move(r);
    }
    return changes[0]-changes[1];
}
// X/W, Y/W, positive W throughout. Remove common endpoint speed zeros
// before testing limiting normals. Interior speed zeros need a separate oracle.
Feet count(Poly x,Poly y,Poly const &w,P sample,Q r)
{
    auto dx=add(mul(derivative(x),w),mul(x,derivative(w)),-1);
    auto dy=add(mul(derivative(y),w),mul(y,derivative(w)),-1);
    Poly speed=add(mul(dx,dx),mul(dy,dy));
    if (speed.empty() || r<=0) return {.resolved=false};
    interior(speed);
    if (query(speed,{1})) return {.resolved=false};
    x=add(x,w,-sample.x);
    y=add(y,w,-sample.y);
    auto h=add(mul(x,dx),mul(y,dy));
    if (h.empty()) return {.resolved=false};
    auto margin=add(add(mul({r*r},mul(w,w)),mul(x,x),-1),mul(y,y),-1);
    Feet result;
    for (int i:{0,1}) {
        auto a=dx,b=dy;
        while (!at(a,i) && !at(b,i)) { a=derivative(a); b=derivative(b); }
        if (at(x,i)*at(a,i)+at(y,i)*at(b,i)==0 && at(margin,i)>=0) ++result.ends;
    }
    interior(h);
    int total=query(h,{1});
    int nonzero=query(h,mul(margin,margin));
    result.side=total-nonzero;
    result.inside=(nonzero+query(h,margin))/2;
    return result;
}
Location sector(P v,Q r,Q a,Q b)
{
    Q m=r*r-dot(v,v);
    if (a<0 || b<0 || m<0) return Location::Out;
    return a==0 || b==0 || m==0 ? Location::Boundary : Location::In;
}
}

P evaluate(Controls const &p,Q t) { return {at(power(p,false),t),at(power(p,true),t)}; }
Q integral(Controls const &p)
{
    auto x=power(p,false),y=power(p,true);
    auto integrand=add(mul(x,derivative(y)),mul(y,derivative(x)),-1);
    Q answer=0;
    for (size_t i=0;i<integrand.size();++i) answer+=integrand[i]/(2*(i+1));
    return answer;
}
Feet normals(Controls const &p,P sample,Q r) { return count(power(p,false),power(p,true),{1},sample,r); }
Feet quarter(P c,P u,P v,P sample,Q r)
{
    // t=tan(theta/2) on [0,1]. Exact rational conic, including skew.
    if (det(u,v)==0) return {.resolved=false};
    return count({c.x+u.x,2*v.x,c.x-u.x},{c.y+u.y,2*v.y,c.y-u.y},{1,0,1},sample,r);
}
Feet circle(P c,Q R,P sample,Q r)
{
    Q d=dot(sample-c,sample-c);
    if (R<=0 || r<=0 || d==0) return {.resolved=false};
    // The two radial directions have distances |sqrt(d)-R| and sqrt(d)+R.
    Feet f;
    Q hi=(R+r)*(R+r),lo=(R-r)*(R-r);
    f.inside=(d<hi && (r>=R || d>lo))+(r>R && d<lo);
    f.side=(d==hi)+(d==lo);
    return f;
}
Location round_cap(P c,P d,P q,Q r) { return sector(q-c,r,dot(d,q-c),1); }
Location round_join(P c,P a,P b,P q,Q r)
{
    if (det(a,b)<=0) throw std::invalid_argument("reference sector orientation");
    return sector(q-c,r,det(a,q-c),det(q-c,b));
}
Location polygon(Controls const &v,P q)
{
    int w=0;
    for (size_t i=0;i<v.size();++i) {
        auto a=v[i],b=v[(i+1)%v.size()];
        auto s=det(b-a,q-a);
        if (!s && dot(q-a,q-b)<=0) return Location::Boundary;
        if (a.y<=q.y && b.y>q.y && s>0) ++w;
        if (a.y>q.y && b.y<=q.y && s<0) --w;
    }
    return w?Location::In:Location::Out;
}
bool painted(Region rule,bool fill,int n)
{
    switch (rule) {
        case Region::Ribbon: return n>0;
        case Region::Inside: return fill && n>0;
        case Region::Outside: return !fill && n>0;
        case Region::Outset: return fill || n>0;
        case Region::Inset: return fill && n==0;
    }
    throw std::invalid_argument("reference rule");
}
} // namespace GKTest::Ref
