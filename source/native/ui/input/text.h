static char hid_char(unsigned k,unsigned mods){
    int shift=mods&MOD_SHIFT;
    if(controls[5]){
        if(k==51)return (!!shift^!!(desk.locks&LOCK_CAPS))?'\307':'\347';
        if(k==135)return shift?'?':'/';
        if(k==HID_1+5&&shift)return '\250';
        if(k>=47&&k<=56)return (shift?"\140{}}\307^\042<>:":"\264[]]\347~',.;")[k-47];
    }
    if(k>=HID_A&&k<=HID_Z)return ((!!shift^!!(desk.locks&LOCK_CAPS))?'A':'a')+k-HID_A;
    if(k>=HID_1&&k<=HID_0)return (shift?"!@#$%^&*()":"1234567890")[k-HID_1];
    if(k>=HID_KP_DIV&&k<=HID_KP_PLUS)return "/*-+"[k-HID_KP_DIV];
    if(k>=HID_KP_1&&k<=HID_KP_DOT)return "1234567890."[k-HID_KP_1];
    if(k==HID_ISO)return shift?'|':92;
    if(k==HID_KP_EQUAL)return '=';
    if(k>=HID_SPACE&&k<=HID_SLASH)return (shift?" _+{}|~:\"~<>?":" -=[]\\#;'`,./")[k-HID_SPACE];
    return 0;
}
