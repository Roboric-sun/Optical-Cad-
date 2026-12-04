#include "optics/model.hpp"
#include <algorithm>
#include <limits>
namespace optics {
bool hasAnamorphicSurfaces(const SequentialSystem& s){return std::any_of(s.surfaces.begin(),s.surfaces.end(),[](const auto& a){return a.enabled && a.profile!=SurfaceProfile::Standard;});}
bool hasAdvancedApertures(const SequentialSystem& s){return std::any_of(s.surfaces.begin(),s.surfaces.end(),[](const auto& a){return a.enabled && (a.aperture.shape!=ApertureShape::Circle || a.aperture.obscuration!=0);});}
bool usesAdvancedSurfaces(const SequentialSystem& s){return hasAnamorphicSurfaces(s)||hasAdvancedApertures(s);}
bool usesPhysicalStop(const SequentialSystem& s){return s.rayAiming == RayAiming::Legacy && (hasCoordinates(s)||hasAnamorphicSurfaces(s));}
bool insideSurfaceAperture(const Surface& s,double x,double y) {
    if(!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(s.semiDiameter)||s.semiDiameter<=0||!std::isfinite(s.aperture.obscuration)||s.aperture.obscuration<0||s.aperture.halfX<=0||s.aperture.halfY<=0)return false;
    const double r=std::hypot(x,y);if ((s.clipSemiDiameter && r > s.semiDiameter + 1e-9) ||
        (s.clearRadius > 0 && r > s.clearRadius + 1e-9) ||
        (s.aperture.obscuration > 0 && r < s.aperture.obscuration) ||
        (s.obscurationOuter > 0 && r >= s.obscurationInner && r < s.obscurationOuter)) return false;
    switch(s.aperture.shape) {
    case ApertureShape::Circle:return true;
    case ApertureShape::Ellipse:return std::hypot(x/s.aperture.halfX,y/s.aperture.halfY)<=1+1e-12;
    case ApertureShape::Rectangle:return std::abs(x)<=s.aperture.halfX+1e-12 && std::abs(y)<=s.aperture.halfY+1e-12;
    }
    return false;
}
static double conicSag(double r,double k,double h) {
    if(r==0)return 0;
    const double a=1-(1+k)*(h/r)*(h/r);
    return a>=0 ? h*(h/r)/(1+std::sqrt(a)) : std::numeric_limits<double>::quiet_NaN();
}
static bool polynomial(const Surface& s){for(double a:s.asphere)if(a!=0)return true;for(double a:s.oddAsphere)if(a!=0)return true;return false;}
double shapedSag(const Surface& s,double x,double y) {
    if(polynomial(s))return std::numeric_limits<double>::quiet_NaN();
    if(s.profile==SurfaceProfile::XYPolynomial){const auto& a=s.xySag;return a[0]*x*x+a[1]*x*y+a[2]*y*y+a[3]*x*x*x+a[4]*x*x*y+a[5]*x*y*y+a[6]*y*y*y;}
    if(s.profile==SurfaceProfile::Biconic) {
        const double cx=s.radiusX==0?0:1/s.radiusX, cy=s.radius==0?0:1/s.radius;
        const double q=1-(1+s.conicX)*cx*cx*x*x-(1+s.conic)*cy*cy*y*y;
        return q>=0 ? (cx*x*x+cy*y*y)/(1+std::sqrt(q)) : std::numeric_limits<double>::quiet_NaN();
    }
    if(s.profile==SurfaceProfile::CylinderX)return conicSag(s.radius,s.conic,x);
    if(s.profile==SurfaceProfile::CylinderY)return conicSag(s.radius,s.conic,y);
    if(s.profile!=SurfaceProfile::Toroidal || s.conic!=0)return std::numeric_limits<double>::quiet_NaN();
    const double zy=conicSag(s.radius,0,y);
    if(s.rotationRadius==0)return zy;
    const double h=s.rotationRadius-zy;
    if(h==0 || std::signbit(h)!=std::signbit(s.rotationRadius))return std::numeric_limits<double>::quiet_NaN();
    return zy+conicSag(h,0,x);
}
Vec3 shapedNormal(const Surface& s,double x,double y) {
    if(!std::isfinite(shapedSag(s,x,y)))throw std::invalid_argument("Точка вне действительной ветви профиля");
    auto derivative=[](double r,double k,double h){if(r==0)return 0.;const double a=1-(1+k)*(h/r)*(h/r);if(a<=0)throw std::invalid_argument("Сингулярная нормаль профиля");return h/(r*std::sqrt(a));};
    double dx=0,dy=0;
    if(s.profile==SurfaceProfile::XYPolynomial){const auto& a=s.xySag;dx=2*a[0]*x+a[1]*y+3*a[3]*x*x+2*a[4]*x*y+a[5]*y*y;dy=a[1]*x+2*a[2]*y+a[4]*x*x+2*a[5]*x*y+3*a[6]*y*y;}
    else if(s.profile==SurfaceProfile::Biconic) {
        const double cx=s.radiusX==0?0:1/s.radiusX,cy=s.radius==0?0:1/s.radius;
        const double q=1-(1+s.conicX)*cx*cx*x*x-(1+s.conic)*cy*cy*y*y;
        if(q<=0)throw std::invalid_argument("Сингулярная нормаль биконики");
        const double r=std::sqrt(q),v=1+r,n=cx*x*x+cy*y*y;
        dx=2*cx*x/v+n*(1+s.conicX)*cx*cx*x/(r*v*v);
        dy=2*cy*y/v+n*(1+s.conic)*cy*cy*y/(r*v*v);
    }
    else if(s.profile==SurfaceProfile::CylinderX)dx=derivative(s.radius,s.conic,x);
    else if(s.profile==SurfaceProfile::CylinderY)dy=derivative(s.radius,s.conic,y);
    else {
        const double zy=conicSag(s.radius,0,y),h=s.rotationRadius-zy;
        dy=derivative(s.radius,0,y);
        if(s.rotationRadius!=0){const double a=1-(x/h)*(x/h);if(a<=0)throw std::invalid_argument("Сингулярная нормаль тора");dx=x/(h*std::sqrt(a));dy/=std::sqrt(a);}
    }
    return Vec3{-dx,-dy,1}.unit();
}
// Real polynomial roots: derivative partitions monotonic intervals and retains
// repeated roots at stationary points. Toroidal candidates are verified against sag.
using Polynomial=std::vector<double>;
static double value(const Polynomial& p,double x){double r=0;for(auto i=p.rbegin();i!=p.rend();++i)r=r*x+*i;return r;}
static std::vector<double> roots(Polynomial p) {
    while(p.size()>1 && p.back()==0)p.pop_back();
    if(p.size()==1)return {};
    if(p.size()==2)return {-p[0]/p[1]};
    const double leading=p.back();for(double& a:p)a/=leading;
    double bound=1;for(size_t i=0;i+1<p.size();++i)bound=std::max(bound,1+std::abs(p[i]));
    Polynomial derivative;for(size_t i=1;i<p.size();++i)derivative.push_back(i*p[i]);
    auto critical=roots(derivative);std::vector<double> cuts{-bound};
    for(double x:critical)if(x>-bound && x<bound)cuts.push_back(x);cuts.push_back(bound);std::sort(cuts.begin(),cuts.end());
    std::vector<double> result;
    for(double x:cuts){double scale=0;for(auto i=p.rbegin();i!=p.rend();++i)scale=scale*std::abs(x)+std::abs(*i);if(std::abs(value(p,x))<=1e-12*std::max(1.,scale))result.push_back(x);}
    for(size_t i=1;i<cuts.size();++i){double a=cuts[i-1],b=cuts[i],fa=value(p,a),fb=value(p,b);if((fa<0)==(fb<0) || fa==0 || fb==0)continue;
        for(int n=0;n<90;++n){const double mid=(a+b)/2,f=value(p,mid);if((f<0)==(fa<0)){a=mid;fa=f;}else b=mid;}result.push_back((a+b)/2);}
    std::sort(result.begin(),result.end());result.erase(std::unique(result.begin(),result.end(),[](double a,double b){return std::abs(a-b)<1e-10;}),result.end());return result;
}
std::optional<SurfaceHit> intersectToroidal(const Surface& s,const RigidFrame& pose,const Ray& ray,bool aperture) {
    if(s.conic!=0 || polynomial(s))return {};
    if(s.rotationRadius==0 || s.radius==0 || s.rotationRadius==s.radius) {
        auto equivalent=s;
        equivalent.profile=s.rotationRadius==s.radius?SurfaceProfile::Standard:s.rotationRadius==0?SurfaceProfile::CylinderY:SurfaceProfile::CylinderX;
        if(s.radius==0)equivalent.radius=s.rotationRadius;
        equivalent.rotationRadius=0;return intersectFramedSurface(equivalent,pose,ray,aperture);
    }
    const Vec3 origin=pose.local(ray.origin),direction=pose.inverseRotate(ray.direction);
    if(!finite(origin)||!finite(direction)||!std::isfinite(direction.norm2())||direction.norm2()<1e-20)return {};
    const double offset=(Vec3{0,0,s.rotationRadius}-origin).dot(direction)/direction.norm2();
    const Vec3 centered=origin+direction*offset-Vec3{0,0,s.rotationRadius};
    const double scale=std::max({1.,std::abs(s.rotationRadius),std::abs(s.radius),centered.norm()});
    const Vec3 o=centered/scale,d=direction;const double R=s.rotationRadius/scale-s.radius/scale,r=s.radius/scale;
    const double q0=o.norm2()+R*R-r*r,q1=2*o.dot(d),q2=d.norm2();
    Polynomial polynomial{q0*q0-4*R*R*(o.x*o.x+o.z*o.z),2*q0*q1-8*R*R*(o.x*d.x+o.z*d.z),q1*q1+2*q0*q2-4*R*R*(d.x*d.x+d.z*d.z),2*q1*q2,q2*q2};
    if(!std::isfinite(scale)||!std::isfinite(offset)||!std::all_of(polynomial.begin(),polynomial.end(),[](double a){return std::isfinite(a);}))return {};
    for(double u:roots(polynomial)) {
        double t=offset+u*scale;if(t < -1e-7 || !std::isfinite(t))continue;
        const auto initial=origin+direction*t;const double initialSag=shapedSag(s,initial.x,initial.y);
        if(!std::isfinite(initialSag) || std::abs(initial.z-initialSag)>1e-4)continue;
        // Refine only a candidate already on the central sag sheet.
        Vec3 point;
        for(int k=0;k<12;++k){point=origin+direction*t;const double z=shapedSag(s,point.x,point.y);if(!std::isfinite(z))break;
            if(std::abs(point.z-z)<1e-10)break;
            const auto normal=shapedNormal(s,point.x,point.y);const double slope=direction.dot(normal)/normal.z;
            if(std::abs(slope)<1e-14)break;t-=(point.z-z)/slope;
        }
        point=origin+direction*t;const double z=shapedSag(s,point.x,point.y);
        if(t < -1e-7 || !std::isfinite(z) || std::abs(point.z-z)>1e-7 || (aperture && !insideSurfaceAperture(s,point.x,point.y)))continue;
        return SurfaceHit{pose.world(point),pose.rotate(shapedNormal(s,point.x,point.y)),std::max(0.,t)};
    }
    return {};
}
// Work on |u| <= 1, then solve the reversed polynomial for u = 1/t.
// Thus a vanishing cubic term cannot stretch the bracket of a nearby root.
static std::vector<double> quadratic(double a, double b, double c) {
    if (a == 0) return b == 0 ? std::vector<double>{} : std::vector<double>{-c / b};
    const double scale = std::max({std::abs(a), std::abs(b), std::abs(c)});
    a /= scale; b /= scale; c /= scale;
    const double ac = 4 * a * c;
    const double disc = std::fma(b, b, -ac);
    if (disc < 0) return {};
    const double q = -.5 * (b + std::copysign(std::sqrt(disc), b));
    if (q == 0) return {0};
    return {q / a, c / q};
}

static void unitCubicRoots(const Polynomial& p, bool reciprocal, std::vector<double>& out) {
    std::vector<double> cuts{-1, 0, 1};
    for (double x : quadratic(3*p[3], 2*p[2], p[1]))
        if (x > -1 && x < 1) cuts.push_back(x);
    std::sort(cuts.begin(), cuts.end());
    auto add = [&](double x) {
        if (reciprocal && x == 0) return;
        const double t = reciprocal ? 1/x : x;
        if (std::isfinite(t)) out.push_back(t);
    };
    for (double x : cuts) {
        // A tangent root has no sign change; compare against roundoff in Horner evaluation.
        const double ax = std::abs(x);
        const double scale = ((std::abs(p[3])*ax + std::abs(p[2]))*ax + std::abs(p[1]))*ax + std::abs(p[0]);
        if (std::abs(value(p,x)) <= 8*std::numeric_limits<double>::epsilon()*scale) add(x);
    }
    for (size_t i=1; i<cuts.size(); ++i) {
        double lo=cuts[i-1], hi=cuts[i], left=value(p,lo), right=value(p,hi);
        if (left == 0 || right == 0 || std::signbit(left) == std::signbit(right)) continue;
        for (;;) {
            const double mid = lo + (hi-lo)*.5;
            if (mid == lo || mid == hi) { add(mid); break; }
            const double y = value(p,mid);
            if (y == 0) { add(mid); break; }
            if (std::signbit(y) == std::signbit(left)) lo=mid; else hi=mid;
        }
    }
}

static std::vector<double> xyRoots(Polynomial p) {
    std::vector<double> result;
    if (p[3] == 0) result = quadratic(p[2],p[1],p[0]);
    else {
        unitCubicRoots(p, false, result);
        std::reverse(p.begin(), p.end());
        unitCubicRoots(p, true, result);
    }
    std::sort(result.begin(), result.end());
    return result;
}

std::optional<SurfaceHit> intersectXYPolynomial(const Surface& s,const RigidFrame& pose,const Ray& ray,bool aperture){
    const auto origin=pose.local(ray.origin),d=pose.inverseRotate(ray.direction);if(!finite(origin)||!finite(d)||d.norm2()<1e-20)return {};
    const double offset=std::abs(d.z)>1e-10?-origin.z/d.z:-origin.dot(d)/d.norm2();const auto o=origin+d*offset;
    const std::array<std::pair<int,int>,7> powers{{{2,0},{1,1},{0,2},{3,0},{2,1},{1,2},{0,3}}};Polynomial p{o.z,d.z,0,0};
    for(size_t k=0;k<powers.size();++k){Polynomial term{1};auto multiply=[&](double a,double b){Polynomial next(term.size()+1);for(size_t i=0;i<term.size();++i){next[i]+=a*term[i];next[i+1]+=b*term[i];}term=next;};
        for(int i=0;i<powers[k].first;++i)multiply(o.x,d.x);for(int i=0;i<powers[k].second;++i)multiply(o.y,d.y);for(size_t i=0;i<term.size();++i)p[i]-=s.xySag[k]*term[i];}
    if(!std::all_of(p.begin(),p.end(),[](double a){return std::isfinite(a);}))return {};
    for(double u:xyRoots(p)){double t=offset+u;if(t<-1e-7||!std::isfinite(t))continue;const auto point=origin+d*t;
        const double z=shapedSag(s,point.x,point.y);
        if(!finite(point)||!std::isfinite(z)||std::abs(point.z-z)>1e-7||(aperture&&!insideSurfaceAperture(s,point.x,point.y)))continue;
        return SurfaceHit{pose.world(point),pose.rotate(shapedNormal(s,point.x,point.y)),std::max(0.,t)};}
    return {};
}
}
