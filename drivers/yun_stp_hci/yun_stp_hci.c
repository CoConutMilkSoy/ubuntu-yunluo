// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/skbuff.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include <net/bluetooth/bluetooth.h>
#include <net/bluetooth/hci_core.h>
#include <wmt_exp.h>

#define BT_TASK_INDX 0
#define H4_CMD 1
#define H4_ACL 2
#define H4_SCO 3
#define H4_EVT 4
#define H4_ISO 5
#define BTIF_MAX_FRAME 4096

struct yun_h4 { u8 *data; u8 type, hdr, size_len; };
struct yun_stp {
 struct hci_dev *hdev;
 struct mutex lock;
 struct yun_h4 rx;
 bool opened;
 u8 data[BTIF_MAX_FRAME];
};
static struct yun_stp *dev;
static void rx_data(const u8 *data, int len);
static int yun_open(struct hci_dev *hdev)
{
 struct yun_stp *p=hci_get_drvdata(hdev);int r;
 mutex_lock(&p->lock);
 if(p->opened){mutex_unlock(&p->lock);return -EBUSY;}
 r=mtk_wcn_wmt_func_on(0);
 if(r!=1 && r!=0){mutex_unlock(&p->lock);return -EIO;}
 mtk_wcn_stp_set_bluez(1);p->opened=true;mutex_unlock(&p->lock);return 0;
}
static int yun_close(struct hci_dev *hdev)
{
 struct yun_stp *p=hci_get_drvdata(hdev);int r=0;
 mutex_lock(&p->lock);mtk_wcn_stp_set_bluez(0);
 if(p->opened)r=mtk_wcn_wmt_func_off(0);
 p->opened=false;p->rx.hdr=p->rx.size_len=0;mutex_unlock(&p->lock);return r<0?-EIO:0;
}
static int yun_send(struct hci_dev *hdev,struct sk_buff *skb)
{
 struct yun_stp *p=hci_get_drvdata(hdev);u8 *b;size_t n=skb->len+1;int r;
 if(n>BTIF_MAX_FRAME)return -EMSGSIZE;
 b=kmalloc(n,GFP_ATOMIC);if(!b)return -ENOMEM;b[0]=hci_skb_pkt_type(skb);memcpy(b+1,skb->data,skb->len);
 r=mtk_wcn_stp_send_data(b,n,BT_TASK_INDX);kfree(b);
 if(r<0)return -EIO;if(r==0)return -EAGAIN;return r==(int)n?0:-EIO;
}
static void process_h4(struct yun_stp *p)
{
 struct yun_h4 *r=&p->rx;unsigned int n;struct sk_buff *skb;
 if(!r->type){r->type=r->data[0];memmove(r->data,r->data+1,1);r->hdr=0;r->size_len=0;}
 switch(r->type){case H4_EVT:r->hdr=2;r->size_len=1;break;case H4_ACL:r->hdr=4;r->size_len=2;break;case H4_SCO:r->hdr=3;r->size_len=1;break;case H4_ISO:r->hdr=4;r->size_len=2;break;default:r->type=0;return;}
 if(!r->hdr)return;
 if(r->hdr<r->size_len+1){r->hdr=r->size_len+1;return;}
 n=r->size_len==2?get_unaligned_le16(r->data+r->hdr-2):r->data[r->hdr-1];
 if(n>BTIF_MAX_FRAME-r->hdr){r->type=0;r->hdr=r->size_len=0;return;}
 if(r->size_len==2&&r->type==H4_ISO)n&=0x3fff;
 if(r->hdr+n>BTIF_MAX_FRAME){r->type=0;r->hdr=r->size_len=0;return;}
 if(r->hdr+n==r->size_len+1)return;
 skb=bt_skb_alloc(r->hdr+n,GFP_ATOMIC);if(!skb){r->type=0;r->hdr=r->size_len=0;return;}
 hci_skb_pkt_type(skb)=r->type;memcpy(skb_put(skb,r->hdr+n),r->data,r->hdr+n);
 hci_recv_frame(p->hdev,skb);r->type=0;r->hdr=r->size_len=0;
}
static void rx_data(const u8 *data,int len)
{
 struct yun_stp *p=READ_ONCE(dev);if(!p||!data||len<=0)return;
 mutex_lock(&p->lock);
 while(len--){if(p->rx.hdr>=BTIF_MAX_FRAME){p->rx.type=0;p->rx.hdr=p->rx.size_len=0;}p->rx.data[p->rx.hdr++]=*data++;process_h4(p);}
 mutex_unlock(&p->lock);
}
static int __init yun_init(void)
{
 struct hci_dev *h;struct yun_stp *p;int r;
 if(!of_machine_is_compatible("mediatek,MT6789"))return -ENODEV;
 if(!mtk_wcn_stp_is_ready())return -EPROBE_DEFER;
 if(mtk_wcn_stp_register_if_rx(rx_data))return -EIO;
 h=hci_alloc_dev();if(!h)return -ENOMEM;p=kzalloc(sizeof(*p),GFP_KERNEL);if(!p){hci_free_dev(h);return -ENOMEM;}
 mutex_init(&p->lock);p->hdev=h;p->rx.data=p->data;hci_set_drvdata(h,p);h->bus=HCI_UART;h->dev_type=HCI_PRIMARY;h->open=yun_open;h->close=yun_close;h->send=yun_send;h->manufacturer=70;h->hdev->dev_type=HCI_PRIMARY;strscpy(h->name,"hci-stp",sizeof(h->name));WRITE_ONCE(dev,p);
 r=hci_register_dev(h);if(r<0){WRITE_ONCE(dev,NULL);kfree(p);hci_free_dev(h);mtk_wcn_stp_register_if_rx(NULL);return r;}
 pr_info("yun_stp_hci: registered HCI 0x%x manufacturer %u\n",h->id,h->manufacturer);return 0;
}
static void __exit yun_exit(void){struct yun_stp*p=READ_ONCE(dev);if(!p)return;hci_unregister_dev(p->hdev);mtk_wcn_stp_set_bluez(0);mtk_wcn_stp_register_if_rx(NULL);kfree(p);WRITE_ONCE(dev,NULL);}
module_init(yun_init);module_exit(yun_exit);MODULE_LICENSE("GPL");MODULE_DESCRIPTION("MT6789 STP to BlueZ H4 bridge");
