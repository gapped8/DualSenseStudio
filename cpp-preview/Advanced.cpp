#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "Calibration.h"
#include "WindowTheme.h"
#include <algorithm>
#include <objidl.h>
#include <gdiplus.h>

namespace {
struct Panel {
    Controller device;
    bool preview;
    const CaptureInput& input;
    int initialPage;
    HFONT body=nullptr,strong=nullptr,title=nullptr;
    ~Panel() { DeleteObject(body); DeleteObject(strong); DeleteObject(title); }
    enum class Phase { Idle, Waiting, Manual, Quick, Range, Finish, Result };
    Phase phase=Phase::Idle;
    bool alternate=false;
    int count=0,progress=0;
    ULONGLONG started=0;
    bool running() const { return phase!=Phase::Idle && phase!=Phase::Result; }

    bool connected=false;
    static constexpr int Diagnostics=-1;
    int page=0;
    StickCalibration::Info info;
    std::wstring stats,notice;

    StickCalibration session;
    StickValues current{};
    bool ready=false;
    HWND window{};

    void status(const wchar_t* text) { SetDlgItemTextW(window,1203,text); }
    bool confirm(const wchar_t* text) {
        return MessageBoxW(window,text,L"Avanzate",MB_ICONWARNING|MB_YESNO|MB_DEFBUTTON2)==IDYES;
    }
    bool backup(StickValues& v,bool save=false) {
        auto key=L"Software\\DualSense Studio\\Cpp\\StickBackup\\"+device.name;
        auto id=device.factoryToken.empty()?device.identity:device.factoryToken;
        if (id.empty()) return false;
        DWORD size=sizeof(v);
        if (save) return RegSetKeyValueW(HKEY_CURRENT_USER,key.c_str(),id.c_str(),REG_BINARY,v.data(),size)==ERROR_SUCCESS;
        return RegGetValueW(HKEY_CURRENT_USER,key.c_str(),id.c_str(),RRF_RT_REG_BINARY,nullptr,v.data(),&size)==ERROR_SUCCESS
            && size==sizeof(v) && session.Valid(v);
    }
    void display(bool ok,const wchar_t* message) {
        ready=ok && !preview;
        for (int i=0;i<12;++i) {
            HWND field=GetDlgItem(window,1300+i);
            SendMessageW(field,EM_SETLIMITTEXT,5,0);
            SendMessageW(field,EM_SETREADONLY,!ready,0);
            if (ok) SetDlgItemInt(window,1300+i,current[i],FALSE);
            else SetWindowTextW(field,L"");
        }
        for (int id : {1211,1212,1213,1215}) EnableWindow(GetDlgItem(window,id),ready);
        notice=message;
        status(message);
        EnableWindow(GetDlgItem(window,1232),ok);
        for(int id:{1230,1231}) EnableWindow(GetDlgItem(window,id),connected || preview);
    }
    void read() {
        bool ok=session.ReadValues(current);
        display(ok,ok?L"Le modifiche sono temporanee. Prova gli stick prima di salvare sul controller."
                     :L"Valori degli assi non disponibili. Puoi calibrare centro e corsa in modalità temporanea. Regolazione fine e salvataggio richiedono valori validi.");
    }
    void select(int next) {
        page=next;
        if(page>=5) SetTimer(window,9,16,nullptr);
        else KillTimer(window,9);
        for(int id=1211;id<=1311;++id) {
            HWND h=GetDlgItem(window,id);
            if(!h || id==1216 || (id>=1220 && id<=1224)) continue;
            bool fine=id==1213 || id==1234 || (id>=1260 && id<1270) || id>=1300;
            bool show=(id>=1280 && id<=1286)?page>=5:id==1270?((page>=1 && page<=3) || page==Diagnostics):fine?page==4:page==0;
            ShowWindow(h,show?SW_SHOWNA:SW_HIDE);
        }
        auto field=[&](int i){wchar_t t[96]{}; GetDlgItemTextW(window,i,t,96); return std::wstring(t);};
        std::wstring text;
        if(page==Diagnostics) {
            if(!connected && !preview) {
                text=L"BATTERIA  /  USB\r\n\r\nController non verificato. Ricollega lo stesso controller e premi Rileggi.";
            } else {
                text=L"BATTERIA  /  USB\r\nStato e livello\t"+(device.battery.empty()?std::wstring(L"Non disponibili"):device.battery)+
                    L"\r\nTensione riportata\t"+(info.voltage.empty()?L"Non disponibile":info.voltage)+
                    L"\r\n\r\nVERIFICA DELLA RICARICA\r\n";
                switch(device.batteryState) {
                    case BatteryState::Suspended: text+=L"Il controller ha sospeso la ricarica."; break;
                    case BatteryState::Error: text+=L"Il controller segnala un errore di ricarica."; break;
                    case BatteryState::Unavailable: text+=L"Stato di carica non ricevuto. Premi Rileggi per riprovare."; break;
                    case BatteryState::Full: text+=L"Il controller segnala carica completa. Il 100% non garantisce autonomia senza cavo."; break;
                    default: text+=L"Nessun errore di ricarica segnalato dal controller."; break;
                }
                if(info.voltage.empty()) text+=L"\r\nTensione non ricevuta o non valida.";
                text+=L"\r\n\r\nPROVA SENZA CAVO\r\nScollega il cavo e premi PS. Se non si accende, fai controllare batteria e connettore."
                      L"\r\nVia USB non è possibile verificare se la batteria alimenta il controller da sola.";
            }
        } else if(page==1) {
            text=L"CONTROLLER\r\nModello\t"+device.name+L"\r\nNumero di serie\t"+field(1251)+
                L"\r\nScheda\t"+field(1252)+L"\r\nBatteria\t"+field(1255)+L"    "+field(1256)+
                L"\r\n\r\nFIRMWARE\r\nBuild\t"+field(1253)+L"\r\nVersione\t"+field(1254)+L"\r\n"+info.details;
        } else if(page==2) {
            if(stats.empty() && connected) stats=session.Stats(info.update);
            text=stats;
        } else if(page==3) {
            text=L"DIAGNOSTICA USB\r\nIdentita verificata\t"+std::wstring(connected?L"Si":L"No")+
                L"\r\nValori di calibrazione\t"+(ready?L"Validi":L"Non verificati")+L"\r\n\r\n"+info.debug;
        }
        if((page>=1 && page<=3) || page==Diagnostics) SetDlgItemTextW(window,1270,text.empty()?L"Dati USB non disponibili.":text.c_str());
        status(preview?L"Anteprima con dati simulati. Le modifiche sono disattivate.":
            page==Diagnostics?L"Premi Rileggi per aggiornare i dati USB. La tensione è quella comunicata dal controller.":
            !connected?L"Collega il controller via USB e selezionalo con Cambia controller.":
            page==4?L"Correggi il minimo, il centro e il massimo di ciascun asse. Applica e prova gli stick prima di salvare.":
            page==1?L"Seleziona il testo e premi Ctrl+C per copiare i dati.":
            page==2?L"Contatori memorizzati dal controller. Premi Rileggi per aggiornarli.":
            page==3?L"Diagnostica in sola lettura. Seleziona il testo e premi Ctrl+C per copiarlo.":notice.c_str());
        InvalidateRect(window,nullptr,TRUE);
    }
    void refresh() {
        connected=!preview && session.Connect(device);
        for(int id:{1210,1214}) EnableWindow(GetDlgItem(window,id),connected);
        stats.clear();
        info={};
        if(preview) {
            current={111,333,105,52,3486,3800,3592,3664,1967,2053,2165,2030};
            info.serial=L"DEMO-0001";
            info.firmware=L"0110002A";
            info.build=L"Jul 4 2025 10:10:32";
            device.batteryState=BatteryState::Charging;
            device.battery=L"In carica · circa 55%";
            info.voltage=L"3676 mV";
            stats=L"UTILIZZO TOTALE\r\nAttivo\t52 h 11 min\r\nIn carica\t10 h\r\nVibrazione\t2 h\r\n\r\nPRESSIONI DEI TASTI\r\nCroce\t1250\r\nCerchio\t854";
            display(true,L"Anteprima");
        } else if(connected) {
            RefreshUsbBattery(device);
            info=session.Details();
            read();
        } else display(false,L"Controller non verificato.");
        auto set=[&](int id,const std::wstring& value) {
            SetDlgItemTextW(window,id,value.empty()?L"-":value.c_str());
        };
        set(1251,info.serial); set(1252,device.board); set(1253,info.build);
        set(1254,info.firmware); set(1255,device.battery); set(1256,info.voltage);
        if(page==Diagnostics) lock(false);
        select(page);
    }
    void init() {
        ApplyWindowTheme(window);
        auto font=[&](int size,int weight) {
            return CreateFontW(-size,0,0,0,weight,FALSE,FALSE,FALSE,
                DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        };
        body=font(15,FW_NORMAL);
        strong=font(16,FW_SEMIBOLD);
        title=font(28,FW_BOLD);
        for(HWND h=GetWindow(window,GW_CHILD);h;h=GetWindow(h,GW_HWNDNEXT)) {
            int id=GetDlgCtrlID(h);
            auto f=id==1280?title:(id==1240 || id==1201 || id==1282 || (id>=1260 && id<=1263))?strong:body;
            SendMessageW(h,WM_SETFONT,(WPARAM)f,FALSE);
        }
        auto title=device.name+(preview?L"    Anteprima":device.bluetooth?L"    Bluetooth":L"    USB");
        SetDlgItemTextW(window,1201,title.c_str());
        int tab=150;
        SendDlgItemMessageW(window,1270,EM_SETTABSTOPS,1,(LPARAM)&tab);
        refresh();
        if(initialPage && connected) intro(initialPage==5);
    }
    void label(int id,const std::wstring& text) { SetDlgItemTextW(window,id,text.c_str()); }
    void bar(int percent) {
        progress=percent;
        InvalidateRect(GetDlgItem(window,1283),nullptr,FALSE);
    }
    void lock(bool busy) {
        for(int id:{1220,1221,1222,1223,1224,1216,IDCANCEL}) EnableWindow(GetDlgItem(window,id),!busy);
        EnableWindow(GetDlgItem(window,1210),!busy && page<5 && (connected || (page==Diagnostics && !preview && !device.bluetooth)));
        EnableMenuItem(GetSystemMenu(window,FALSE),SC_CLOSE,MF_BYCOMMAND|(busy?MF_GRAYED:MF_ENABLED));
    }
    void positionButton(bool single) {
        RECT r{single?200:288,187,0,0};
        MapDialogRect(window,&r);
        SetWindowPos(GetDlgItem(window,1284),nullptr,r.left,r.top,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
    }
    void intro(bool center) {
        positionButton(false);
        select(center?5:6);
        lock(false);
        bar(0);
        label(1280,center?L"Calibrazione del centro":L"Calibrazione della corsa");
        label(1281,center?L"Sposta entrambi gli stick nella direzione indicata e rilasciali. Ripeti per i quattro angoli.\r\nPer la calibrazione rapida lascia gli stick a riposo durante i cinque campioni.":
            L"Ruota entrambi gli stick lungo il bordo per quattro giri completi.\r\nIn modalità esperta decidi tu quando concludere, senza conto alla rovescia.");
        label(1282,center?L"↖     ↗     ↙     ↘":L"4 giri per stick");
        label(1284,L"Avvia procedura guidata");
        label(1285,center?L"Calibrazione rapida":L"Modalità esperta");
        EnableWindow(GetDlgItem(window,1284),TRUE);
        SetFocus(GetDlgItem(window,1284));
        status(preview?L"Anteprima simulata. Nessun comando USB.":L"La calibrazione è temporanea. Una volta avviata, completa tutti i passaggi senza scollegare il controller.");
    }
    void complete(bool ok) {
        KillTimer(window,8);
        if(!preview) { session.Close(); input(Capture::Stop); }
        phase=Phase::Result;
        lock(false);
        label(1280,ok?L"Calibrazione completata":L"Calibrazione non confermata");
        label(1281,ok?L"Torna al test e verifica gli stick. Le modifiche restano temporanee fino al salvataggio.":
            L"Controlla il cavo USB e ricollega il controller prima di riprovare.");
        label(1282,preview?L"Simulazione":ok?L"Procedura conclusa":L"Risposta USB assente o non valida");
        label(1284,L"Torna a Calibrazione");
        EnableWindow(GetDlgItem(window,1284),TRUE);
        SetFocus(GetDlgItem(window,1284));
        if(ok) bar(100);
        status(preview?L"Nessuna modifica effettuata.":L"Il salvataggio permanente richiede una conferma separata.");
    }
    ULONGLONG motionStart=0;
    void step() {
        motionStart=GetTickCount64();
        static const wchar_t* directions[]={L"↖   In alto a sinistra",L"↗   In alto a destra",L"↙   In basso a sinistra",L"↘   In basso a destra"};
        label(1280,directions[count]);
        label(1281,L"Sposta entrambi gli stick nella direzione indicata e rilasciali.\r\nQuando sono tornati al centro, premi Continua.");
        label(1282,L"Passaggio "+std::to_wstring(count+1)+L" di 4");
        label(1284,L"Continua");
        EnableWindow(GetDlgItem(window,1284),TRUE);
        SetFocus(GetDlgItem(window,1284));
        if(!preview) status(L"Segui il cerchio bianco con entrambi gli stick. I punti colorati mostrano la posizione reale.");
        bar(count*25);
    }
    void start(bool alt) {
        if(!preview) {
            auto c=input(Capture::Read);
            if(!c.signal) return status(L"Segnale USB assente. Ricollega il controller.");
            if(page==5 && alt && !c.centered) return status(L"Rilascia gli stick prima di iniziare.");
            StickValues old{};
            if(ready && !backup(old) && !backup(current,true)) return status(L"Backup non riuscito. Operazione annullata.");
        }
        count=0;
        alternate=alt;
        motionStart=GetTickCount64();
        phase=Phase::Waiting;
        lock(true);
        ShowWindow(GetDlgItem(window,1285),SW_HIDE);
        positionButton(true);
        EnableWindow(GetDlgItem(window,1284),FALSE);
        label(1284,L"Attendi…");
        label(1281,L"Preparazione in corso. Lascia gli stick a riposo.");
        label(1282,L"");
        if(!SetTimer(window,8,page==5 && !alt?100:1000,nullptr)) complete(false);
    }
    void drawSticks(const DRAWITEMSTRUCT& item) {
        using namespace Gdiplus;
        const int width=item.rcItem.right,height=item.rcItem.bottom;
        if(width<=0 || height<=0) return;
        const auto c=preview?CalibrationInput{true,true}:input(Capture::Read);
        const float t=float((GetTickCount64()-motionStart)%2000)/2000.f;
        const float pi=3.14159265f;
        const float radius=height*.405f,cy=height*.5f;
        Bitmap frame(width,height,PixelFormat32bppPARGB);
        {
            Graphics g(&frame);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.Clear(Color(12,21,34));
            for(int side=0;side<2;++side) {
                const float cx=width*(side?.72f:.28f);
                const auto& lap=side?c.right:c.left;
                Color ink=side?Color(255,118,211):Color(66,219,255);
                SolidBrush base(Color(19,35,55)),dot(ink),glow(Color(55,ink.GetR(),ink.GetG(),ink.GetB()));
                Pen grid(Color(50,77,104),1.2f),rim(ink,3.f);
                g.FillEllipse(&base,cx-radius,cy-radius,2*radius,2*radius);
                g.DrawEllipse(&grid,cx-radius,cy-radius,2*radius,2*radius);
                g.DrawLine(&grid,cx-radius,cy,cx+radius,cy);
                g.DrawLine(&grid,cx,cy-radius,cx,cy+radius);
                float x=((side?c.rx:c.lx)-127.5f)/127.5f,y=((side?c.ry:c.ly)-127.5f)/127.5f;
                const float length=std::max(1.f,std::hypot(x,y));
                x/=length; y/=length;
                float gx=0,gy=0;
                if(phase==Phase::Manual && count<4) {
                    const float travel=.7071f*std::pow(std::sin(pi*t),2.f);
                    gx=count%2?travel:-travel; gy=count<2?-travel:travel;
                } else if(phase==Phase::Range) {
                    gx=std::sin(2*pi*t); gy=-std::cos(2*pi*t);
                    for(int i=0;i<48;++i)
                        if(lap.sectors[i] || lap.laps==4 || (preview && i<48*t))
                            g.DrawArc(&rim,cx-radius,cy-radius,radius*2,radius*2,
                                preview?i*7.5f-90:i*7.5f-3.75f,6.6f);
                }
                if(preview) { x=gx; y=gy; }
                else if(phase==Phase::Manual || phase==Phase::Range) {
                    Pen guide(Color(225,234,244,255),2.f);
                    g.DrawEllipse(&guide,cx+gx*radius-9,cy+gy*radius-9,18.f,18.f);
                }
                if(c.signal) {
                    const float px=cx+radius*x,py=cy+radius*y;
                    g.FillEllipse(&glow,px-13,py-13,26.f,26.f);
                    g.FillEllipse(&dot,px-7,py-7,14.f,14.f);
                }
            }
        }
        Graphics target(item.hDC);
        target.DrawImage(&frame,0,0,width,height);
    }
    void tick() {
        using A=CalibrationAction;
        using R=CalibrationResult;
        auto run=[&](A action,R expected) { return preview || session.Run(device,action)==expected; };
        auto c=preview?CalibrationInput{true,true}:input(Capture::Read);
        if(!c.signal) return complete(false);
        if(phase==Phase::Waiting) {
            if(page==5) {
                if(!run(A::BeginCenter,R::CenterActive)) return complete(false);
                started=GetTickCount64();
                phase=alternate?Phase::Quick:Phase::Manual;
                if(alternate) {
                    label(1281,L"Acquisizione del centro. Non toccare gli stick.");
                    bar(30);
                } else step();
            } else {
                if(!run(A::BeginRange,R::RangeActive)) return complete(false);
                if(!preview) input(Capture::Start);
                phase=Phase::Range;
                motionStart=started=GetTickCount64();
                label(1281,L"Ruota lentamente entrambi gli stick lungo il bordo.\r\nRilasciali al centro prima di concludere.");
                if(alternate) label(1282,L"Modalità esperta");
                label(1284,alternate?L"Concludi":L"Concludi (15)");
                EnableWindow(GetDlgItem(window,1284),alternate);
            }
            SetTimer(window,8,100,nullptr);
        } else if(phase==Phase::Quick || (phase==Phase::Manual && !IsWindowEnabled(GetDlgItem(window,1284)))) {
            if(!c.centered) {
                if(GetTickCount64()-started>=10000) {
                    complete(false);
                    label(1282,L"Stick fuori centro. Scollega e ricollega il controller.");
                    return;
                }
                status(L"Rilascia entrambi gli stick per acquisire il centro.");
                return;
            }
            if(!run(A::SampleCenter,R::CenterActive)) return complete(false);
            ++count;
            if(phase==Phase::Manual && count<4) {
                SetTimer(window,8,100,nullptr);
                return step();
            }
            bool quick=phase==Phase::Quick;
            if(quick) {
                label(1282,L"Campione "+std::to_wstring(count)+L" di 5");
                bar(30+10*count);
                if(count<5) return;
            }
            phase=Phase::Finish;
            bar(90);
            label(1281,L"Verifica della calibrazione…");
            SetTimer(window,8,quick?100:700,nullptr);
        } else if(phase==Phase::Finish) {
            complete(run(A::FinishCenter,R::Done));
        } else if(phase==Phase::Range && !alternate) {
            int elapsed=int((GetTickCount64()-started)/1000);
            if(preview) c.left.laps=c.right.laps=std::min(4,elapsed/2);
            bool done=c.left.laps>=4 && c.right.laps>=4;
            int seconds=done?0:std::max(0,15-elapsed);
            int pct=int((c.left.fraction()+c.right.fraction())*50);
            bar(pct);
            label(1282,L"Sinistro  "+std::to_wstring(c.left.laps)+L" / 4       "+std::to_wstring(pct)+L"%       Destro  "+std::to_wstring(c.right.laps)+L" / 4");
            label(1284,seconds?L"Concludi ("+std::to_wstring(seconds)+L")":L"Concludi");
            EnableWindow(GetDlgItem(window,1284),!seconds);
            if(elapsed>=5) status(done?L"Quattro giri completati. Rilascia gli stick e premi Concludi.":
                seconds?L"Continua a ruotare entrambi gli stick fino a coprire tutto il bordo.":L"Puoi concludere ora oppure completare i quattro giri per stick.");
        }
    }
    void action(int id) {
        if(!IsWindowEnabled(GetDlgItem(window,id)) || !IsWindowVisible(GetDlgItem(window,id))) return;
        if(id==1284 || id==1285) {
            if(phase==Phase::Idle) return start(id==1285);
            if(phase==Phase::Manual) {
                EnableWindow(GetDlgItem(window,1284),FALSE);
                started=GetTickCount64();
                label(1284,L"Acquisizione…");
                SetTimer(window,8,150,nullptr);
            } else if(phase==Phase::Range) {
                complete(preview || session.Run(device,CalibrationAction::FinishRange)==CalibrationResult::Done);
            } else if(phase==Phase::Result) {
                phase=Phase::Idle;
                page=0;
                refresh();
            }
            return;
        }
        if(running()) return;
        if(id>=1220 && id<=1224) {
            bool reload=phase==Phase::Result;
            phase=Phase::Idle;
            page=id==1224?Diagnostics:id-1220;
            if(page==Diagnostics) reload=true;
            if(reload) refresh(); else select(page);
            lock(false);
            return;
        }
        if(id==1230 || id==1231) return intro(id==1230);
        if(id==1233) return select(1);
        if(id==1234) return select(0);
        if(id==1232) return select(4);
        if(preview || !IsWindowEnabled(GetDlgItem(window,id))) return;
        if(id==1210) return refresh();

        if (id==1214) {
            if (confirm(L"Riavviare il controller? Le modifiche temporanee andranno perse.")) {
                if (session.Reboot()) EndDialog(window,IDOK);
                else status(L"Riavvio non riuscito.");
            }
            return;
        }
        if (!ready) return;
        StickValues v{},saved{};
        bool exists=backup(saved);
        if (id==1211) {
            if (exists && !confirm(L"Sostituire il backup locale con i valori attivi sul controller?")) return;
            if (!session.ReadValues(v)) return display(false,L"Lettura non riuscita.");
            status(backup(v,true)?L"Backup salvato su questo PC per il controller selezionato.":L"Backup non riuscito.");
            return;
        }
        if (id==1212) {
            if (!exists) return status(L"Nessun backup valido per questo controller sul PC.");
            if (!confirm(L"Applicare temporaneamente i valori del backup?")) return;
            v=saved;
        } else {
            for (int i=0;i<12;++i) {
                BOOL valid=FALSE;
                UINT n=GetDlgItemInt(window,1300+i,&valid,FALSE);
                if (!valid || n>65535) return status(L"Inserisci un numero valido in ogni campo.");
                v[i]=WORD(n);
            }
            if (!session.Valid(v)) return status(L"Per ogni asse il centro deve essere tra minimo e massimo. Limite Edge 4095.");
        }
        if (id==1215) {
            if (v!=current) return status(L"Apri Regolazione fine e applica i valori modificati, oppure premi Rileggi per scartarli.");
            if (!confirm(L"Sovrascrivere la calibrazione permanente del controller selezionato? Verranno salvati anche eventuali cambiamenti di centro e corsa. Non scollegare il cavo USB.")) return;
        }
        if (!exists && !backup(current,true)) return status(L"Impossibile creare il backup locale. Operazione annullata.");
        if (id==1215) {
            if (session.Commit(v)) status(L"Salvataggio confermato. Riavvia il controller per verificare i valori.");
            else display(false,L"Salvataggio non confermato. Ricollega il controller e verifica la calibrazione.");
        } else if (session.Apply(v)) {
            current=v;
            display(true,L"Valori temporanei verificati. Prova gli stick prima di salvare sul controller.");
        } else display(false,L"Modifica non confermata. Rileggi i valori prima di continuare.");
    }
};

INT_PTR CALLBACK dialog(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    auto p=reinterpret_cast<Panel*>(GetWindowLongPtrW(w,DWLP_USER));
    switch (msg) {
    case WM_INITDIALOG:
        SetWindowLongPtrW(w,DWLP_USER,lp);
        p=reinterpret_cast<Panel*>(lp);
        p->window=w;
        p->init();
        return TRUE;
    case WM_TIMER:
        if(p && wp==9 && p->page>=5) InvalidateRect(GetDlgItem(w,1286),nullptr,FALSE);
        if(p && wp==8 && p->running()) p->tick();
        return TRUE;
    case WM_CLOSE:
        if(p && p->running()) return TRUE;
        EndDialog(w,IDCANCEL);
        return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc=BeginPaint(w,&ps);
        SelectObject(dc,GetStockObject(DC_PEN));
        SelectObject(dc,GetStockObject(NULL_BRUSH));
        SetDCPenColor(dc,RGB(44,65,91));
        auto line=[&](int left,int top,int right) {
            RECT r{left,top,right,top};
            MapDialogRect(w,&r);
            MoveToEx(dc,r.left,r.top,nullptr);
            LineTo(dc,r.right,r.top);
        };
        line(12,31,548);
        line(12,263,548);
        if(p && p->page==0) {
            RECT r{12,39,267,222};
            MapDialogRect(w,&r);
            RoundRect(dc,r.left,r.top,r.right,r.bottom,12,12);
            line(12,65,267);
            line(285,124,545);
        }
        EndPaint(w,&ps);
        return TRUE;
    }
    case WM_CTLCOLORDLG: case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: {
        auto dc=reinterpret_cast<HDC>(wp);
        auto bg=msg==WM_CTLCOLOREDIT?RGB(31,48,70):RGB(12,21,34);
        int id=GetDlgCtrlID(HWND(lp));
        SetTextColor(dc,id==1203 || id==1240?RGB(97,224,255):
            id>=1241 && id<=1246?RGB(164,189,220):RGB(225,237,251));
        SetBkColor(dc,bg);
        SetDCBrushColor(dc,bg);
        return (INT_PTR)GetStockObject(DC_BRUSH);
    }
    case WM_DRAWITEM: {
        auto& b=*reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        auto dc=b.hDC;
        RECT r=b.rcItem;
        if(b.CtlID==1286 && p) { p->drawSticks(b); return TRUE; }
        if(b.CtlID==1283 && p) {
            SetDCBrushColor(dc,RGB(34,56,80));
            FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
            r.right=r.right*p->progress/100;
            SetDCBrushColor(dc,RGB(65,201,253));
            FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
            return TRUE;
        }
        bool disabled=b.itemState&ODS_DISABLED;
        bool tab=b.CtlID>=1220 && b.CtlID<=1224;
        bool active=tab && p && b.CtlID==(p->page==Panel::Diagnostics?1224:1220+(p->page>=4?0:p->page));
        bool accent=b.CtlID>=1230 && b.CtlID<=1232 || b.CtlID==1213 || b.CtlID==1284;
        int old=SaveDC(dc);
        if(p) SelectObject(dc,tab || accent || b.CtlID==1215?p->strong:p->body);
        SelectObject(dc,GetStockObject(NULL_PEN));
        SelectObject(dc,GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc,RGB(12,21,34));
        FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc,disabled?RGB(31,43,59):b.itemState&ODS_SELECTED?RGB(32,85,155):
            tab?(active?RGB(34,61,97):RGB(12,21,34)):accent?RGB(18,103,225):
            b.CtlID==1214?RGB(182,46,68):RGB(43,63,88));
        RoundRect(dc,0,0,r.right,r.bottom,10,10);
        if(active) {
            RECT line{0,r.bottom-3,r.right,r.bottom};
            SetDCBrushColor(dc,RGB(86,189,255));
            FillRect(dc,&line,(HBRUSH)GetStockObject(DC_BRUSH));
        }
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,disabled?RGB(143,161,182):tab&&!active?RGB(113,188,255):RGB(245,249,255));
        wchar_t label[64]{};
        GetWindowTextW(b.hwndItem,label,64);
        DrawTextW(dc,label,-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        InflateRect(&r,-3,-3);
        if ((b.itemState&ODS_FOCUS) && !(b.itemState&ODS_NOFOCUSRECT)) DrawFocusRect(dc,&r);
        RestoreDC(dc,old);
        return TRUE;
    }
    case WM_COMMAND: {
        int id=LOWORD(wp);
        if (id==IDCANCEL) { if(!p || !p->running()) EndDialog(w,IDCANCEL); }
        else if (id==1216) {
            auto resource=FindResourceW(nullptr,MAKEINTRESOURCEW(121),RT_RCDATA);
            auto text=(const char*)LockResource(LoadResource(nullptr,resource));
            if (text) MessageBoxA(w,std::string(text,SizeofResource(nullptr,resource)).c_str(),"DualShock Calibration GUI - MIT",MB_OK);
        } else if (p && ((id>=1210 && id<=1234) || id==1284 || id==1285) && HIWORD(wp)==BN_CLICKED) p->action(id);
        else return FALSE;
        return TRUE;
    }
    }
    return FALSE;
}
}
void ShowAdvanced(HWND owner,const Controller& controller,bool preview,const CaptureInput& input,int initialPage) {
    Panel panel{controller,preview,input,initialPage};
    if (DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(120),owner,dialog,(LPARAM)&panel)==-1)
        MessageBoxW(owner,L"Impossibile aprire il pannello.",L"Avanzate",MB_ICONERROR);
}
