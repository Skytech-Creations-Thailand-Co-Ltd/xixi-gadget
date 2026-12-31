extern int xixi_speaker_level(void);
extern int xixi_speaker_set(uint8_t);
static lv_obj_t *spk_label;
static void volume_refresh(void) {
    lv_label_set_text_fmt(spk_label,"%d%%",xixi_speaker_level());
}
static void volume_press(lv_event_t *ev) {
    int action=(int)(intptr_t)lv_event_get_user_data(ev);
    xixi_speaker_set(action>0?101:102);
    volume_refresh();
}
static void show_volume(lv_event_t *ev) {

    volume_refresh();
    lv_obj_set_hidden(volume_page,false);
    lv_obj_move_foreground(volume_page);
}
static void close_volume(lv_event_t *ev){lv_obj_set_hidden(volume_page,true);}
static void build_volume(void)
{
    volume_page=lv_obj_create(s_settings);
    style_panel(volume_page,0x050B18,0);
    lv_obj_set_size(volume_page,466,466);
    lv_obj_set_pos(volume_page,0,0);
    lv_obj_set_scrollable(volume_page,false);
    lv_obj_set_hidden(volume_page,true);
    lv_obj_align(make_label(volume_page,"VOLUME",0xffffff,&lv_font_montserrat_14),LV_ALIGN_TOP_MID,0,35);
    const char *titles[]={"Gadget speaker"};
    for(int i=0;i<1;i++) {
        int y=198;
        lv_obj_align(make_label(volume_page,titles[i],0x77F0D9,&lv_font_montserrat_14),LV_ALIGN_TOP_MID,0,y-29);
        lv_obj_t *value=make_label(volume_page,"",0xffffff,&lv_font_montserrat_14);
        lv_obj_align(value,LV_ALIGN_TOP_MID,0,y+13);
        spk_label=value;
        for(int sign=-1;sign<=1;sign+=2) {
            lv_obj_t *b=lv_button_create(volume_page);
            style_panel(b,0x1D3450,16);
            lv_obj_set_style_bg_color(b,color(0x356082),LV_STATE_PRESSED);
            lv_obj_set_style_opa(b,LV_OPA_40,LV_STATE_DISABLED);
            lv_obj_set_size(b,66,48);
            lv_obj_align(b,LV_ALIGN_TOP_MID,sign*122,y);
            lv_obj_center(make_label(b,sign<0?"-":"+",0xffffff,&lv_font_montserrat_14));
            lv_obj_add_event_cb(b,volume_press,LV_EVENT_CLICKED,(void *)(intptr_t)((i+1)*sign));
        }
    }
    lv_obj_t *back=make_action(volume_page,"BACK",close_volume);
    lv_obj_set_size(back,122,44);
    lv_obj_align(back,LV_ALIGN_TOP_MID,0,362);
    volume_refresh();
}
