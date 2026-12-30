"""Local WPA2 enrollment. The signed diagnostic carries only a sealed packet."""
import base64
import hashlib
import os
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import AESCCM
from cryptography.hazmat.primitives.kdf.concatkdf import ConcatKDFHash
from cryptography.hazmat.primitives.kdf.argon2 import Argon2id
import dell_switch as bridge

MARK = b"OptiPlex-Enroll-v1".ljust(233,b"\0")
DOMAIN = b"LabEnroll1"

def patch(image, packet=None):
    if image.count(MARK)!=1 or packet is not None and len(packet)!=201:
        raise ValueError("Expected one empty enrollment slot")
    return image.replace(MARK, MARK[:31]+(b"\1"+bytes(201) if packet is None else b"\2"+packet))

def verify(offer):
    ticket, signed = offer[:16],offer[16:]
    if len(offer)!=112:
        raise ValueError("Invalid offer size")
    pin=(bridge.LAB/"known_hosts").read_bytes().split(maxsplit=1)
    if pin[0]!=b"optiplex-wifi":
        raise ValueError("Unexpected host pin")
    serialization.load_ssh_public_key(pin[1].strip()).verify(signed[32:],DOMAIN+ticket+signed[:32])
    return ticket,signed[:32]

def seal(offer,ssid,password,master):
    ticket,pk=verify(offer)
    if not all(lo<=len(x)<=hi and all(32<=b<127 for b in x)
               for x,lo,hi in [(ssid,1,32),(password,8,63),(master,12,63)]) or password==master:
        raise ValueError("Invalid fields")
    sender=X25519PrivateKey.generate()
    header=ticket+sender.public_key().public_bytes_raw()+os.urandom(12)
    shared=sender.exchange(X25519PublicKey.from_public_bytes(pk))
    key=ConcatKDFHash(hashes.SHA256(),32,DOMAIN+header[:48]+pk).derive(shared)
    salt=os.urandom(28)
    kek=Argon2id(salt=salt[:16],length=32,iterations=2,lanes=1,memory_cost=19456).derive(master)
    pmk=hashlib.pbkdf2_hmac("sha1",password,ssid,4096,32)
    return header+AESCCM(key).encrypt(header[48:],salt+kek+ssid.ljust(33,b"\0")+pmk,header)

def run(action,image):
    path=bridge.LAB/"enrollment.pub"
    if action=="wifi-key":
        result=bridge.switch("O",patch(image),diagnose=True)
        prefix="tx="+result["id"]+" K"
        line=result["last_native"]
        if not line.startswith(prefix):
            raise SystemExit("Dell did not issue a new enrollment key")
        offer=bytes.fromhex(result["id"])+base64.b64decode(line[len(prefix):],validate=True)
        verify(offer)
        path.write_bytes(offer)
        print("Paired Dell enrollment key verified")
        return
    offer=path.read_bytes()
    verify(offer)
    packet=dialog(offer)
    if packet is None:
        raise SystemExit("Cancelled")
    path.unlink()
    return check_boots(image,packet)


def check_boots(image,packet):
    first=bridge.switch("O",patch(image,packet),diagnose=True)
    if " ip=1 " not in first["last_native"]:
        raise SystemExit("No DHCP lease on enrollment boot")
    print("Checking automatic reconnect with unmodified image",flush=True)
    for attempt in range(2):
        result=bridge.switch("O",image,diagnose=True)
        line=result["last_native"]
        if " prof=A " not in line or " ip=1 " not in line or not result["native_ssh"]:
            raise SystemExit("Reconnection not confirmed")
        print("Authenticated reconnection",attempt+1,flush=True)
    return result


def dialog(offer):
    import tkinter as tk
    from tkinter import ttk
    window=tk.Tk()
    window.title("OptiPlex | Wi-Fi do Dell")
    window.resizable(False,False)
    window.configure(bg="#f5f7fb")
    frame=tk.Frame(window,bg="#f5f7fb",padx=28,pady=22)
    frame.pack()
    def label(text,size=10,color="#34475e",bold=False):
        w=tk.Label(frame,text=text,bg="#f5f7fb",fg=color,justify="left",
                   font=("Segoe UI",size,"bold" if bold else "normal"))
        w.pack(anchor="w")
        return w
    label("DELL PAREADO    /    OPTIPLEX",9,"#126b60",True)
    label("Cadastrar rede Wi-Fi",19,"#10243c",True)
    label("WPA2-Personal  |  O Dell precisa estar ao alcance desta rede.")
    fields=[]
    for name in ("Nome exato da rede (SSID)","Senha do Wi-Fi","Senha mestra do OptiPlex","Confirme a senha mestra"):
        tk.Frame(frame,height=10,bg="#f5f7fb").pack()
        label(name,10,"#10243c",True)
        field=ttk.Entry(frame,width=43,font=("Segoe UI",12),show="*" if fields else "")
        field.pack(fill="x",ipady=4)
        fields.append(field)
    label("Crie uma senha mestra diferente da senha da rede.\nGuarde-a para recuperar o perfil em outro computador.",9)
    status=label("Use de 12 a 63 caracteres na senha mestra.",9,"#126b60")
    result=[]
    def submit(event=None):
        try:
            name,wifi,master,confirm=(f.get().encode("ascii") for f in fields)
            if not 1<=len(name)<=32:
                raise ValueError("O nome da rede precisa ter entre 1 e 32 caracteres.")
            if not 8<=len(wifi)<=63:
                raise ValueError("A senha da rede precisa ter entre 8 e 63 caracteres.")
            if not 12<=len(master)<=63 or master==wifi:
                raise ValueError("Escolha uma senha mestra diferente, de 12 a 63 caracteres.")
            if master!=confirm:
                raise ValueError("A confirmação da senha mestra não confere.")
            result.append(seal(offer,name,wifi,master))
        except UnicodeError:
            status.configure(text="Use caracteres sem acento, compatíveis com o Native.",fg="#aa3121")
            return
        except ValueError as exc:
            status.configure(text=str(exc),fg="#aa3121")
            return
        for field in fields:
            field.delete(0,"end")
        window.destroy()
    actions=tk.Frame(frame,bg="#f5f7fb")
    actions.pack(fill="x",pady=(16,0))
    ttk.Button(actions,text="Cancelar",command=window.destroy).pack(side="left",ipady=5)
    tk.Button(actions,text="Enviar ao Dell e testar",command=submit,bg="#09675c",fg="white",
              relief="flat",padx=18,pady=8,font=("Segoe UI",10,"bold")).pack(side="right")
    window.bind("<Return>",submit)
    window.bind("<Escape>",lambda e:window.destroy())
    window.attributes("-topmost",True)
    window.after(1500,lambda:window.attributes("-topmost",False))
    fields[0].focus_set()
    print("Local enrollment window ready",flush=True)
    window.mainloop()
    return result[0] if result else None
