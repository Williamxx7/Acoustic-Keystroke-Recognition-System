#include "keyboard.h"
#include "storage.h"
#include "optag.h"
#include "mel_bridge.h"
#include "led.h"
#include <libwebsockets.h>
#include <cjson/cJSON.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

//https://github.com/iamscottmoyers/simple-libwebsockets-example
//https://gist.github.com/zYeoman/8dffbb612d10c3a11912cb26027f4236
//https://github.com/iamscottmoyers/simple-libwebsockets-example/blob/master/client.c
//https://android.googlesource.com/platform/external/libwebsockets/+/33a60348/minimal-examples/raw/minimal-raw-netcat/minimal-raw-netcat.c

#define HTTP_PORT 6767
#define MAX_IN 4096
#define QUEUE_SIZE 256
#define QUEUE_MSG 512
#define MAX_HELD 16

static int recording = 0;
static char participant[128] = "";
static char session_id[64] = "";

static char queue[QUEUE_SIZE][QUEUE_MSG];
static unsigned queue_read = 0, queue_write = 0;
//websocket instans
static struct lws *browser_wsi = NULL;
//håndtere og programmet skal kører. 
//sig_atomic_t er bestemt type der sørger for læsning og skrivning sker i en process
static volatile sig_atomic_t running = 1;

struct per_session_data {char input[MAX_IN]; size_t input_len;};

//til emils kode 
static struct audio_recorder recorder = {0};
static char wav_path[160];
static char session_dir[128];

static void stop_handler(int sig){
    running = 0;
}



static int sample_counter = 0;
static struct { char key[32]; int id; } held[MAX_HELD];

static void reset_samples(void){
    sample_counter = 0;
    memset(held, 0, sizeof(held));
}

static int sample_for(const char *key, const char *event){
    if (strcmp(event, "key_down") == 0) {
        // tasten er allerede nede, samme id
        for (int i = 0; i < MAX_HELD; i++)
            if (held[i].id && strcmp(held[i].key, key) == 0) return held[i].id;

        for (int i = 0; i < MAX_HELD; i++) {
            if (!held[i].id) {
                snprintf(held[i].key, sizeof(held[i].key), "%s", key);
                held[i].id = ++sample_counter;
                return held[i].id;
            }
        }
        return 0;
    }

    if (strcmp(event, "key_up") == 0) {
        for (int i = 0; i < MAX_HELD; i++) {
            if (held[i].id && strcmp(held[i].key, key) == 0) {
                int id = held[i].id;
                held[i].id = 0;
                return id;
            }
        }
    }
    return 0;
}

static void timestamp(char *out, size_t size){
    struct timespec ts;
    struct tm t;
    char base[24];
    clock_gettime(CLOCK_REALTIME, &ts);
    gmtime_r(&ts.tv_sec, &t);
    strftime(base, sizeof(base), "%Y-%m-%dT%H:%M:%S", &t);
    snprintf(out, size, "%s.%03dZ", base, (int)(ts.tv_nsec / 1000000) % 1000);
}

static void timestamp_file_creation(char *out, size_t size){
    struct timespec ts_f = {0};
    clock_gettime(CLOCK_REALTIME, &ts_f);
    snprintf(out, size, "%lld", (long long)ts_f.tv_sec);
}

static void queue_json(cJSON *json){
    char *o = cJSON_PrintUnformatted(json);
    unsigned next = (queue_write + 1) % QUEUE_SIZE;
    
    //Tjekker om alt er i orden inden json sendes til browser
    if (o && browser_wsi && next != queue_read && strlen(o) < QUEUE_MSG) {
        strcpy(queue[queue_write], o);
        queue_write = next;
        lws_callback_on_writable(browser_wsi);
    }
    free(o);
}

//kommunikation til browser om recordings 
static void send_state(void){

    cJSON *message = cJSON_CreateObject();
    cJSON_AddStringToObject(message, "type", "state");
    cJSON_AddBoolToObject(message, "recording", recording);
    if (recording) {
        cJSON_AddStringToObject(message, "session_id", session_id);
        cJSON_AddStringToObject(message, "participant", participant);
    } else {
        cJSON_AddNullToObject(message, "session_id");
        cJSON_AddNullToObject(message, "participant");
    }
    queue_json(message);
    cJSON_Delete(message);

}

static void send_error(const char *message){
    cJSON *msg = cJSON_CreateObject();
    cJSON_AddStringToObject(msg, "type", "error");
    cJSON_AddStringToObject(msg, "message", message);
    queue_json(msg);
    cJSON_Delete(msg);
}

static void stop_recording(void){
    if (!recording) return;

    recording = 0;
    led_set(0);
    reset_samples();
    int recording_stop_result = stop_record(&recorder);
    storage_stop();

    if (recording_stop_result != 0) {
        send_error("Kunne ikke afslutte optagelsen");
        return;
    }

    int python_processing_result = process_recording_with_python(wav_path);
    if (python_processing_result != 0)
        send_error("Python mel-behandling fejlede");
}

//henter tekstbesked fra json
static const char *get_string(const cJSON *message, const char *name, const char *fallback){
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(message, name);
    return cJSON_IsString(item) ? item->valuestring : fallback;
}

// tal fra json
static int get_int(const cJSON *message, const char *name){
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(message, name);
    return cJSON_IsNumber(item) ? item->valueint : 0;
}

// komunikation med broswer til at håndtere stop, start, fejl osv
static void browser_message(const char *data, size_t length){

    cJSON *message = cJSON_ParseWithLength(data, length);

    if(!message) return;

    const char *type = get_string(message, "type", "");
    char ts[40];

    timestamp(ts, sizeof(ts));

   if (strcmp(type, "start") == 0 && !recording) {
        snprintf(participant, sizeof(participant), "%s", get_string(message, "participant", "Unknown"));
        timestamp_file_creation(session_id, sizeof(session_id));
                
        if (storage_new_session_dir(session_dir, sizeof(session_dir), session_id) != 0) {
            send_error("kunne ikke oprette sessionmappe");
        } else if (storage_start(session_dir, participant, session_id, ts) == 0) {
            recording = 1;
            storage_add_text(get_int(message, "text_id"), get_string(message, "text", ""), ts);
        
            snprintf(wav_path, sizeof(wav_path), "%s/audio.wav", session_dir);
            //starter mikrofon via emils kode
            if (configure_wavFile(&recorder, wav_path) != 0) {
                send_error("kunne ikke oprette wav-fil");

            } else if (start_recording(&recorder) != 0) {
                send_error("kunne ikke starte lydoptagelse");
            } else {
                led_set(1);
            }

        } else {
            send_error("fejl i oprettlse af fil");
        } send_state();
    
    } else if (strcmp(type, "stop") == 0 && recording) {
        stop_recording();
        send_state();
    
    } else if (strcmp(type, "text") == 0 && recording) {
        storage_add_text(get_int(message, "text_id"), get_string(message, "text", ""), ts);
    }
    cJSON_Delete(message);


}


//skal kunne kaldes fra keyboard.c for keypress
static void on_key(const char *key, const char *event, const char *ts){

    if (!recording) return;

    int id = sample_for(key, event);
    if (id == 0) return;

    char sample_id[8];
    snprintf(sample_id, sizeof(sample_id), "%03d", id);

    storage_add_key_event(sample_id, key, event, ts);

    cJSON *message = cJSON_CreateObject();
    cJSON_AddStringToObject(message, "type", "key");
    cJSON_AddStringToObject(message, "sample_id", sample_id);
    cJSON_AddStringToObject(message, "key", key);
    cJSON_AddStringToObject(message, "event", event);
    cJSON_AddStringToObject(message, "timestamp", ts);
    queue_json(message);
    cJSON_Delete(message);
}

static int callback_http_ws(struct lws *wsi, enum lws_callback_reasons reason, void *user, void *in, size_t len){
//https://libwebsockets.org/lws-api-doc-v3.0-stable/html/md_READMEs_README_8coding.html
//https://android.googlesource.com/platform/external/libwebsockets/+/ce37ee96/plugins/generic-sessions/protocol_lws_messageboard.c
//https://android.googlesource.com/platform/external/libwebsockets/+/cbc8f0d9c/minimal-examples/ws-server/README.md
//https://android.googlesource.com/platform/external/libwebsockets/+/33a60348/minimal-examples/raw/minimal-raw-netcat/minimal-raw-netcat.c
//https://libwebsockets.org/lws-api-doc-v3.0-stable/html/group__httpft.html


    struct per_session_data *psd = user;
    
    switch (reason){
        
        //http forspørgelser
        case LWS_CALLBACK_HTTP:{
            const char *uri = in;
            if (uri && (strcmp(uri, "/") == 0 || strcmp(uri, "/index.html") == 0))
                return lws_serve_http_file(wsi, "index.html", "text/html; charset=utf-8", NULL, 0) < 0 ? -1 : 0;
            
            lws_return_http_status(wsi, HTTP_STATUS_NOT_FOUND, "Not found");
            return -1;
        }
    
        //opretter forbindelse
        case LWS_CALLBACK_ESTABLISHED:
            browser_wsi = wsi;
            psd->input_len = 0;
            queue_read = queue_write;
            send_state();
            return 0;
        
        //modtager
        case LWS_CALLBACK_RECEIVE:
            if (len + psd->input_len >= sizeof(psd->input))
                return -1;
            
            memcpy(psd->input + psd->input_len, in, len);
            psd->input_len += len;

            if (lws_is_final_fragment(wsi) && lws_remaining_packet_payload(wsi) == 0) {
                if (!lws_frame_is_binary(wsi)) browser_message(psd->input, psd->input_len);
                psd->input_len = 0;
            }
            return 0;
        
        //besked til browser
        case LWS_CALLBACK_SERVER_WRITEABLE:
            if (queue_read != queue_write){
                unsigned char buf[LWS_PRE + QUEUE_MSG];
                size_t n = strlen(queue[queue_read]);
                memcpy(buf + LWS_PRE, queue[queue_read], n);
            
                if (lws_write(wsi, buf + LWS_PRE, n, LWS_WRITE_TEXT) < 0) 
                    return -1;
                
                queue_read = (queue_read + 1) % QUEUE_SIZE;
                        
                if (queue_read != queue_write) lws_callback_on_writable(wsi);
        }
        return 0;

        case LWS_CALLBACK_RAW_RX_FILE:
            if (keyboard_process(on_key) < 0) running = 0;
            return 0;

        case LWS_CALLBACK_CLOSED:
            if (browser_wsi == wsi) {
                browser_wsi = NULL;
                stop_recording();
        }
        queue_read = queue_write;
        return 0;

    default:
        return 0;


    }
}

int main(int argc, char **argv){

    //sæt program navn og tastaturenhed
    if (argc != 2) {
        fprintf(stderr, "Brug: %s /dev/input/eventX\n", argv[0]);
        return 1;
    }

    //åbner keyboard
    if (keyboard_open(argv[1]) != 0) return 1;

    //server konfiguration
    static const struct lws_protocols protocols[] = {
        {   "http", callback_http_ws, 
            sizeof(struct per_session_data), MAX_IN, 0, NULL, 0 
        },
        LWS_PROTOCOL_LIST_TERM
    };

    
    struct lws_context_creation_info info;
    memset(&info, 0, sizeof(info));
    info.port = HTTP_PORT;
    info.protocols = protocols;
    info.gid = -1;
    info.uid = -1;

    //opret server
    struct lws_context *context = lws_create_context(&info);
    if (!context) {
        fprintf(stderr, "fejl med libwebsockets\n");
        keyboard_close();
        return 1;
    }


    if (!lws_adopt_descriptor_vhost(
        //gør at websocket også holder øje med tastatur 
        lws_get_vhost_by_name(context, "default"), LWS_ADOPT_RAW_FILE_DESC,(lws_sock_file_fd_type){ .filefd = keyboard_fd() }, "http", NULL)) {
    
        //fejlhåndering 
        fprintf(stderr, "kunne ikke tilføje tastaturet i websocket\n");
        lws_context_destroy(context);
        keyboard_close();
        return 1;
    }

    // sætter ctrl c til at aflsutte
    signal(SIGINT, stop_handler);
    signal(SIGTERM, stop_handler);
    printf("Kører på http://<RASPBERRY_PI_IP>:%d (tastatur: %s, dansk layout)\n", HTTP_PORT, argv[1]);

    //tjekker om lydkort kan åbnes
    if (configure_settings(&recorder) != 0) {
        fprintf(stderr, "kunne ikke åbne lydkort\n");
        keyboard_close();
        lws_context_destroy(context);
    return 1;
    }

    led_open();

    //løkke for program b
    while (running && lws_service(context, 50) >= 0) {}
        stop_recording();
        lws_context_destroy(context);
        cleanup(&recorder);
        keyboard_close();
        
    return 0;

}