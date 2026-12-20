#include "kicad_acceptance.h"
#include "board.h"
#include "design_parity.h"
#include "filesystem.h"
#include "json_extractor.h"
#include "netlist_kicad.h"
#include "schematic.h"
#include <stdio.h>
#include <string.h>

static bool eq(const char *a,const char *b){return a&&b&&strcmp(a,b)==0;}
static const char *txt(const IRNode *node,size_t index){const IRNode *n=ir_child_at(node,index);return n?n->text:NULL;}
static void pin_position(const IRNode *node,const char *number,int64_t *x,int64_t *y,size_t *count){
  if(!node||node->kind!=IR_NODE_LIST)return;
  if(eq(txt(node,0),"pin")&&eq(txt(ir_list_find(node,"number"),1),number)){
    const IRNode *at=ir_list_find(node,"at");int64_t px,py;
    if(ir_atom_to_nm(ir_child_at(at,1),&px)==IR_STATUS_OK&&ir_atom_to_nm(ir_child_at(at,2),&py)==IR_STATUS_OK){*x=px;*y=py;++*count;}
  }
  for(const IRNode *c=node->first_child;c;c=c->next)pin_position(c,number,x,y,count);
}
static bool explicit_nc(const SchematicIR *sch,const char *ref,const char *pin){
  const SchematicSymbol *sym=NULL;size_t matched=0;
  for(size_t i=0;i<sch->symbol_count;++i)if(eq(sch->symbols[i].reference,ref)){sym=&sch->symbols[i];++matched;}
  if(matched!=1||!sym->on_board||sym->unit!=1||sym->rotation_mdeg||sym->mirrored_x||sym->mirrored_y)return false;
  size_t count=0;int64_t x=0,y=0;
  for(size_t i=0;i<sch->library_symbol_count;++i)if(eq(sch->library_symbols[i].lib_id,sym->lib_id))pin_position(sch->library_symbols[i].raw_node,pin,&x,&y,&count);
  if(count!=1)return false;
  x+=sym->position.x;y=sym->position.y-y;count=0;
  for(size_t i=0;i<sch->no_connect_count;++i)if(sch->no_connects[i].position.x==x&&sch->no_connects[i].position.y==y)++count;
  return count==1;
}
static IRNode *net_node(Arena *a,uint32_t id,const char *name){
  IRNode *n=ir_node_list_named(a,"net"),*i=ir_node_atom_u64(a,id),*s=ir_node_string(a,name);
  return n&&i&&s&&ir_list_append(n,i)==IR_STATUS_OK&&ir_list_append(n,s)==IR_STATUS_OK?n:NULL;
}
int copper_reconcile_nc(const char *board,const char *sch,const char *netlist,const char *output){
  Arena a;arena_init(&a,65536u);Board b;BoardDiag bd;SchematicIR s;SchematicDiag sd;KicadNetlist nl;KicadNetlistDiag nd;
  int rc=2;const char *failure="input parse failed";char *serialized=NULL;size_t length=0,changes=0;
  if(!board||!sch||!netlist||!output||fs_file_exists(output))goto done;
  if(board_load_kicad(board,&a,&b,&bd)!=BOARD_OK||schematic_load_kicad(sch,&a,&s,&sd)!=SCHEMATIC_OK||kicad_netlist_load(netlist,&a,&nl,&nd)!=KICAD_NETLIST_OK)goto done;
  failure="ambiguous duplicate KiCad netlist nodes or net names";
  for(size_t i=0;i<nl.node_count;++i)for(size_t j=0;j<i;++j)
    if(eq(nl.nodes[i].reference,nl.nodes[j].reference)&&eq(nl.nodes[i].pin,nl.nodes[j].pin))goto done;
  for(size_t i=0;i<nl.net_count;++i)for(size_t j=0;j<i;++j)
    if(eq(nl.nets[i].name,nl.nets[j].name)||eq(nl.nets[i].code,nl.nets[j].code))goto done;
  failure="requires an unrouted board with retained source IR";
  if(b.track_count||b.arc_track_count||b.via_count||b.zone_count||!b.source_root)goto done;
  if(b.net_count>SIZE_MAX-b.pad_count)goto done;
  BoardNet *nets=arena_alloc_array(&a,sizeof(*nets),b.net_count+b.pad_count);
  if(!nets)goto done;
  memcpy(nets,b.nets,b.net_count*sizeof(*nets));b.nets=nets;
  uint32_t max_id=0;for(size_t i=0;i<b.net_count;++i)if(nets[i].id>max_id)max_id=nets[i].id;
  IRNode *root=(IRNode *)b.source_root;IRNode *first=NULL;
  for(IRNode *n=root->first_child;n;n=n->next)if(eq(txt(n,0),"footprint")){first=n;break;}
  if(!first)goto done;
  failure="only unique explicit NC markers and KiCad singleton NC names can be reconciled";
  for(size_t i=0;i<b.pad_count;++i){BoardPad *p=&b.pads[i];if(p->footprint>=b.footprint_count||!p->number)goto done;
    const char *ref=b.footprints[p->footprint].reference;
    const KicadNetlistNode *node=kicad_netlist_find_node(&nl,ref,p->number);
    if(!node||p->net)continue;
    if(node->net_index>=nl.net_count)goto done;
    const KicadNetlistNet *net=&nl.nets[node->net_index];
    if(!net->name||strncmp(net->name,"unconnected-(",13)||net->node_count!=1||!explicit_nc(&s,ref,p->number)||max_id==UINT32_MAX||!p->raw_node)goto done;
    for(size_t j=0;j<b.net_count;++j)if(eq(nets[j].name,net->name))goto done;
    uint32_t id=++max_id;IRNode *top=net_node(&a,id,net->name),*padnet=net_node(&a,id,net->name),*pad=(IRNode *)p->raw_node,*old=(IRNode *)ir_list_find(pad,"net");
    if(!top||!padnet||(old&&ir_node_detach(old)!=IR_STATUS_OK)||ir_list_append(pad,padnet)!=IR_STATUS_OK||ir_list_insert_before(root,first,top)!=IR_STATUS_OK)goto done;
    nets[b.net_count++]=(BoardNet){id,net->name};p->net=id;++changes;
  }
  failure="strict schematic/netlist/PCB parity failed; no output published";
  DesignParitySummary summary;
  if(!design_parity_check(&s,&b,&nl,NULL,&summary))goto done;
  IRWriteOptions opt=ir_write_options_default();opt.pretty=true;opt.final_newline=true;
  failure="exclusive serialization failed";
  if(ir_to_string(root,&opt,&serialized,&length,NULL)!=IR_STATUS_OK||fs_write_file_atomic_exclusive(output,serialized,length)!=FS_OK)goto done;
  Board readback;
  failure="saved output failed independent readback parity (retain as failed evidence)";
  if(board_load_kicad(output,&a,&readback,&bd)!=BOARD_OK||!design_parity_check(&s,&readback,&nl,NULL,&summary))goto done;
  printf("NC assignments reconciled: %zu; native saved-board parity PASS. External KiCad parity still required.\n",changes);rc=0;
 done:
  if(rc)fprintf(stderr,"NC reconciliation FAILED: %s\n",failure);
  ir_string_free(serialized);arena_destroy(&a);return rc;
}
static bool array(const CopperJsonDocument *d,size_t t){return t!=COPPER_JSON_NO_TOKEN&&d->tokens[t].type==COPPER_JSON_ARRAY;}
static bool string(const CopperJsonDocument *d,size_t o,const char *key,const char **out){return copper_json_token_string(d,copper_json_object_get(d,o,key),d->arena,out)&&*out&&**out;}
static bool count_findings(const CopperJsonDocument *d,size_t t,size_t *errors,size_t *warnings,size_t *excluded){
  if(!array(d,t))return false;
  for(size_t i=0;i<d->tokens[t].child_count;++i){size_t f=copper_json_array_at(d,t,i);const char *severity=NULL,*type=NULL,*description=NULL;
    if(!string(d,f,"severity",&severity)||!string(d,f,"type",&type)||!string(d,f,"description",&description))return false;
    if(eq(severity,"error"))++*errors;else if(eq(severity,"warning"))++*warnings;else return false;
    size_t ex=copper_json_object_get(d,f,"excluded");if(ex!=COPPER_JSON_NO_TOKEN){bool value;if(!copper_json_token_bool(d,ex,&value))return false;if(value)++*excluded;}
  }
  return true;
}
static bool load_report(Arena *a,const char *path,CopperJsonDocument *d,const char *schema){
  const unsigned char *raw=NULL;size_t n=0;const char *actual=NULL;
  return path&&fs_read_file_arena(a,path,&raw,&n)==FS_OK&&n<=64u*1024u*1024u&&copper_json_parse(a,(const char *)raw,n,d,NULL)==COPPER_JSON_OK&&string(d,d->root,"$schema",&actual)&&eq(actual,schema);
}
int copper_check_kicad_reports(const char *erc,const char *drc,bool require_parity){
  Arena a;arena_init(&a,65536u);CopperJsonDocument e,d;size_t ee=0,ew=0,ex=0,de=0,dw=0,dx=0;int rc=2;
  if(!load_report(&a,erc,&e,"https://schemas.kicad.org/erc.v1.json")||!load_report(&a,drc,&d,"https://schemas.kicad.org/drc.v1.json"))goto done;
  size_t sheets=copper_json_object_get(&e,e.root,"sheets");if(!array(&e,sheets)||!e.tokens[sheets].child_count)goto done;
  for(size_t i=0;i<e.tokens[sheets].child_count;++i)if(!count_findings(&e,copper_json_object_get(&e,copper_json_array_at(&e,sheets,i),"violations"),&ee,&ew,&ex))goto done;
  size_t v=copper_json_object_get(&d,d.root,"violations"),u=copper_json_object_get(&d,d.root,"unconnected_items"),p=copper_json_object_get(&d,d.root,"schematic_parity");
  if(!count_findings(&d,v,&de,&dw,&dx)||!count_findings(&d,u,&de,&dw,&dx)||((require_parity||p!=COPPER_JSON_NO_TOKEN)&&!count_findings(&d,p,&de,&dw,&dx)))goto done;
  printf("ERC errors=%zu warnings=%zu excluded=%zu\nDRC errors=%zu warnings=%zu excluded=%zu unconnected=%zu parity=%zu\n",ee,ew,ex,de,dw,dx,d.tokens[u].child_count,p==COPPER_JSON_NO_TOKEN?0:d.tokens[p].child_count);
  rc=(ee||ew||ex||de||dw||dx)?3:0;
  puts(rc?"FINDING GATE: FAIL":"FINDING GATE: ZERO REPORTED FINDINGS (report freshness and rule coverage are separate)");
 done:
  if(rc==2)fputs("FINDING GATE: UNVERIFIED (missing, invalid or incomplete report)\n",stderr);
  arena_destroy(&a);return rc;
}
