import sys,os,torch,numpy as np
import os; B=os.environ.get('AUREA_PARTS_WORK','build/l2dia')
sys.path[:0]=[B+'/scripts/stub',B+'/dl/code/see-through-main/common']
N=['hair','headwear','face','eyes','eyewear','ears','earwear','nose','mouth','neck','neckwear','topwear','handwear','bottomwear','legwear','footwear','tail','wings','objects']
C=np.array([(150,255,90),(140,90,20),(255,220,190),(0,0,0),(120,120,255),(255,80,200),(255,200,0),(255,255,0),(255,0,0),(255,160,60),(0,200,200),(60,60,220),(255,100,100),(100,0,160),(0,110,60),(110,60,0),(200,200,60),(180,180,255),(90,90,90),(255,0,255)],np.uint8)
def load():
    from modules.semanticsam import SemanticSam
    with torch.device('meta'): m=SemanticSam(class_num=19)
    sd=torch.load(B+'/dl/teacher/checkpoint-18000.pt',map_location='cpu',weights_only=True,mmap=True); sd=sd.get('state_dict',sd)
    r=m.load_state_dict(sd,strict=False,assign=True); print('faltam',r.missing_keys[:5],'sobram',r.unexpected_keys[:5])
    return m.eval().cuda()   # NUNCA .half(): fp16 estoura e tudo vira "topwear"
@torch.inference_mode()
def run(m,img):
    with torch.autocast("cuda",dtype=torch.bfloat16): return m.inference(img)[0].float()        # logits 19xHxW
