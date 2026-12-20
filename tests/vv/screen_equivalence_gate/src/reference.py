"""Independent scalar finite volume development reference; no product linkage."""
from array import array
import math

METRICS = ['resistance','signed_transverse_flux','local_drop','peak_temperature','peak_position','original_position_temperature']


def grid_reference(geometry, gradient, n, window):
    h = window/n
    def copper(x,y):
        if geometry in ('horizontal','gap','island'):
            return abs(y)<0.5 and (geometry=='horizontal' or abs(x)>0.5 if geometry!='island' else abs(x)<1)
        if geometry=='vertical':
            return abs(x)<0.5
        if geometry=='plus45':
            return abs(y-x)<math.sqrt(0.5)
        if geometry=='minus45':
            return abs(y+x)<math.sqrt(0.5)
        # Contact/via tasks require a 3-D geometry adapter; no fictitious through path.
        return False
    fractions = []
    for i in range(n):
        for j in range(n):
            if geometry == 'island':
                x0, y0 = i*h-window/2, j*h-window/2
                overlap_x = max(0., min(x0+h, 1.)-max(x0, -1.))
                overlap_y = max(0., min(y0+h, .5)-max(y0, -.5))
                fractions.append(overlap_x*overlap_y/(h*h))
            else:
                fractions.append(float(copper((i+.5)*h-window/2,(j+.5)*h-window/2)))
    k = array('d',(1.+399.*fraction for fraction in fractions))
    edges=[]
    diagonal=array('d',[0.0])*(n*n)
    rhs=array('d',[0.0])*(n*n)
    for i in range(n):
        for j in range(n):
            a=i*n+j
            for di,dj in ((1,0),(0,1)):
                if i+di<n and j+dj<n:
                    b=(i+di)*n+j+dj
                    g=2/(1/k[a]+1/k[b])
                    edges.append((a,b,g)); diagonal[a]+=g; diagonal[b]+=g
            axis=i if gradient=='X' else j
            if axis in (0,n-1):
                g=2*k[a]; diagonal[a]+=g; rhs[a]+=g*(1 if axis==0 else 0)
    def multiply(x):
        y=array('d',(diagonal[a]*x[a] for a in range(n*n)))
        for a,b,g in edges:
            y[a]-=g*x[b]; y[b]-=g*x[a]
        return y
    x=array('d',[0.0])*(n*n); r=array('d',rhs); p=array('d',r)
    rr=sum(v*v for v in r)
    for iteration in range(n*n*2):
        if rr==0:
            break
        ap=multiply(p); den=sum(a*b for a,b in zip(p,ap))
        if den<=0:
            raise ValueError('nonpositive operator')
        alpha=rr/den
        for a in range(n*n):
            x[a]+=alpha*p[a]; r[a]-=alpha*ap[a]
        next_rr=sum(v*v for v in r)
        if next_rr<=1e-24*sum(v*v for v in rhs):
            rr=next_rr; break
        beta=next_rr/rr
        p=array('d',(r[a]+beta*p[a] for a in range(n*n))); rr=next_rr
    flux=sum(2*k[i*n+j]*(1-x[i*n+j]) for i in range(n) for j in range(n) if (i if gradient=='X' else j)==0)
    transverse=sum(g*(x[a]-x[b]) for a,b,g in edges if (b-a==1 if gradient=='X' else b-a==n))
    peak=max(range(len(x)),key=x.__getitem__)
    return dict(copper_cells=sum(f > 0 for f in fractions),copper_area=sum(fractions)*h*h,n=n,window=window,resistance=1/flux,signed_transverse_flux=transverse,local_drop=x[0]-x[-1],peak_temperature=x[peak],peak_position=[peak//n,peak%n],original_position_temperature=x[(n//2)*n+n//2],residual_l2=math.sqrt(rr),geometry_error_bound=h, cells=n*n)


def solve_reference(request):
    if 'analytic' in request:
        if request['analytic']=='uniform_plate':
            resistance=request['length']/request['area']/request['k']
        elif request['analytic']=='series_layers':
            resistance=sum(l/k for l,k in zip(request['lengths'],request['conductivities']))/request['area']
        else:
            resistance=1/sum(request['conductances'])
        return dict(resistance=resistance,temperature_drop=request['power']*resistance,numeric_status='UNVERIFIED')
    if not request.get('authorized'):
        return dict(status='UNVERIFIED',reason='reference authorization missing')
    levels=request['refinements']; windows=request['windows']
    records=[grid_reference(request['synthetic_geometry'],request['gradient'],4*level,w) for w in windows for level in levels]
    return dict(level_count=len(levels),window_count=len(windows),metrics=METRICS,records=records,stability='UNVERIFIED',window_status='UNVERIFIED',eligible=False, limitations=['2-D development reference only; via and pad 3-D adapter unavailable','island uses exact intersection area; other geometries use cell center sampling; subcell stability unsigned'])
