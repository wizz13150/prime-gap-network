"""Scene initialization with one two-vertex skinned torso and a synthetic viewport."""
import unittest

from incident_updates_scene import ASSETS, SCENE, code, run_scene


def captures():
    # Keep the actual projection, vertical translation, controller banding,
    # startup sequence and ResizeObserver registration. No WebGL is required.
    layout = code(SCENE, 'function auditProjectionLayoutPlan(', 'function layoutProjectionKey(')
    initialize = code(SCENE, 'async function initialize()', 'window.pgnAuditApply=')
    capture = code(ASSETS / 'audit_network_controller.js', 'function captureTorso()', 'function torsoSupport(')
    ready_notice = code(ASSETS / 'audit_native_rail.mjs', 'window.chrome?.webview?.postMessage(JSON.stringify({event:\'ready\'}))', '\n')
    return run_scene(layout + initialize + capture + '\nconst pageReady = () => ' + ready_notice + ";\n" + """
const entities=['one'], entity=entities[0], controllers=new Map();
const history=[], events=[], hips={}, side={clone(){return this}}, front=side;
const window={chrome:{webview:{postMessage:wire=>events.push(JSON.parse(wire).event)}}};
let scene,torsoProfile,ready=false,latest=null,pendingPreview=null,plan,resize=null;
const point=y=>({y,sub(o){this.y-=o.y},dot(){return 0}});
const v=()=>point(0),world=()=>point(plan.vertical);
const same=()=>0;
const mesh={isSkinnedMesh:true,skeleton:{bones:[{name:'Hips'}]},
 geometry:{attributes:{skinIndex:{count:2,getX:same,getY:same,getZ:same,getW:same},
 skinWeight:{getX:()=>1,getY:same,getZ:same,getW:same}}},
 getVertexPosition(i){return point(i)},localToWorld(p){p.y+=plan.vertical}};
const rig={traverse(fn){fn(mesh)}};
const camera={mixer:{stopAllAction(){}},userData:{},queueRender(){},
 getObjectByName(){return {scale:{setScalar(){}}}}};
const actor={clientHeight:0,clientWidth:960,updateComplete:Promise.resolve(),
 pause(){},jumpCameraToGoal(){},[Symbol('scene')]:camera};
const document={body:actor};
let initializing=false;
function staging(){
 const {clientHeight:height,clientWidth:width}=actor;
 plan=auditProjectionLayoutPlan({width,height,bodyHeight:height,widths:[1,1,1,1]},[1,0,0,0,0,1]);
}
const normalizeActors=()=>{},names=()=>{},native=msg=>events.push(msg.event),requestLayout=staging;
class ResizeObserver {constructor(fn){this.fn=fn}observe(){resize=this.fn}disconnect(){resize=null}}
window.pgnCreateAuditController=()=>{captureTorso();return torsoProfile};
async function trial(height,width=960){
 actor.clientWidth=width;
 ready=false;plan=null;resize=null;controllers.clear();events.length=0;actor.clientHeight=height;
 pageReady();
 let error='';
 try{await initialize()}catch(e){
   if(!(e instanceof TypeError && String(e).includes('min')))throw e;
   error=e.message;
 }
 const views=[],initial=ready;
 for(const h of [60,260]){
   actor.clientWidth=960;actor.clientHeight=h;
   if(resize)await resize();
   views.push({input:h,layout:plan?.height,ready,finite:Number.isFinite(plan?.vertical)});
 }
 return {initial,error,views,events:[...events],controllers:controllers.size};
}
(async()=>{const good=await trial(60),hidden=await trial(0);console.log(JSON.stringify({good,hidden,narrow:await trial(60,0)}))})()
  .catch(e=>{console.error(e);process.exitCode=1;});
""")


class F26(unittest.TestCase):
    def setUp(self):
        cases = captures()
        self.assertEqual(cases['good']['events'], ['ready'])
        self.assertEqual(cases['good']['controllers'], 1)
        self.assertEqual(cases['good']['views'][-1]['layout'], 260)
        self.hidden = cases['hidden']
        self.assertEqual(self.hidden, cases['narrow'])
        self.assertFalse(self.hidden['initial'])

    def test_f26_zero_height_then_60_and_260(self):
        self.assertEqual(self.hidden['error'], '', self.hidden)
        self.assertEqual(self.hidden['events'], ['ready'])
        for frame in self.hidden['views']:
            self.assertTrue(frame['ready'] and frame['finite'])
            self.assertEqual(frame['layout'], frame['input'])
