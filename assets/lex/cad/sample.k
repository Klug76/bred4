$# LS-DYNA Keyword file (synthetic sample for Bred4)
$# Fictional model, IDs and values only.
*KEYWORD
*TITLE
Synthetic free-format plate
*PARAMETER
$     PRMR       VAL
r  thick,2.0
r  dt,1.0e-5
*CONTROL_TERMINATION
$   endtim    endcyc     dtmin    endeng    endmas
0.002,,,,
*CONTROL_TIMESTEP
$   dtinit      scft      isdo    tslimt      dt2ms      lctm     erode     ms1st
,0.9,,,,,,
*CONTROL_ENERGY
$     hgen      rwen    slnten     rylen
2,1,2,1
*DATABASE_GLSTAT
&dt,,,1
*DATABASE_MATSUM
&dt,,,1
*SET_NODE_LIST
$      sid       da1       da2       da3       da4
1,,,,,MECH
$     nid1      nid2      nid3      nid4      nid5      nid6      nid7      nid8
1,2,3,4,5,6,7,8
*PART
Synthetic plate
1,1,1
*SECTION_SHELL
1,2,1.0,2
1.5,1.5,1.5,1.5
*MAT_ELASTIC
1,7.8e-9,2.1e5,0.3
*mat_add_erosion
$ synthetic erosion thresholds
3,888,888,0.01
*ELEMENT_SHELL
1,1,1,2,3,4
2,1,2,3,4,5
*NODE
1,0.0,0.0,0.0
2,&thick,0.0,0.0
*INCLUDE
include/part_demo.k
*END
