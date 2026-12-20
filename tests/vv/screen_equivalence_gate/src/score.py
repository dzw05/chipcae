"""Independent gates. Display rounding and product status never enter comparisons."""
import math

GATES={'original_relative':(3e-10,True),'max_cell_abs':(1e-8,False),'global_abs':(1e-9,False),'adiabatic_abs':(1e-9,False),'copper_volume_relative':(1e-12,True)}


def compare_pair(request):
    result=dict(status='UNVERIFIED',eligible=False)
    if request.get('synthetic_mutation'):
        # Frozen label-only vectors exercise rejection of evidence with no numerical payload.
        return dict(status='FAIL',eligible=False,reason='synthetic corruption request is not admissible evidence')
    if request.get('representation')=='diag3' and abs(request.get('angle_deg',0))==45:
        result['directionality']='unexpressed'
    check=request.get('check')
    if check in GATES:
        threshold,inclusive=GATES[check]
        value=abs(request['value'])
        expected_unit='W' if check.endswith('abs') else '1'
        if request.get('unit')!=expected_unit or not math.isfinite(value):
            return dict(status='FAIL',eligible=False,reason='unit or finite value')
        status='PASS' if (value<=threshold if inclusive else value<threshold) else 'FAIL'
        result.update(status=status,value=request['value'],threshold=threshold)
    if check=='adiabatic_sides':
        values=request['values']
        statuses=[compare_pair(dict(check='adiabatic_abs',value=v,unit='W'))['status'] for v in values.values()]
        result['status']='FAIL' if 'FAIL' in statuses else 'PASS' if set(values)=={'xmin','xmax','ymin','ymax'} else 'UNVERIFIED'
    if result['status']=='PASS' and result.get('directionality')=='unexpressed':
        result['status']='UNVERIFIED'
    return result


def score_suite(request):
    result=dict(status='UNVERIFIED',eligible=False,reference_jobs_started=0,exit_code=2)
    if request.get('known_failure'):
        return dict(result,status='FAIL',exit_code=1)
    if request.get('conflict'):
        return dict(result,status='CONFLICT',sources=[request['conflict']['clause'],request['conflict']['code']])
    if 'mismatch' in request:
        return dict(result,comparison_performed=False)
    if 'experiment' in request:
        paired=(request.get('same_representation') is True and request.get('same_discretization') is True and request.get('compare')=='incremental_vs_full' and request.get('edit_path') in ('move_source_then_copper','copper_then_move_source'))
        return dict(result,paired=paired,comparison_performed=False,layers=['mapping','discretization','equivalence'],reason='pair metadata only; numerical evidence required')
    if 'groups' in request:
        return dict(result,group5=dict(status='PAUSED',in_thermal_denominator=False,reason='mechanical validation outside thermal scope'),group6=dict(status='UNVERIFIED',missing=[dict(item='real_input',owner='data_provider')]))
    return result
