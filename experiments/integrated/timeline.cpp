// SPDX-License-Identifier: GPL-3.0-only
// Edit a 10,000 clip timeline through native window messages while video decodes.
// Messages go to this window only. The user's cursor and keyboard are untouched.
#include "device.hpp"
#include <QAbstractNativeEventFilter>
#include <QGuiApplication>
#include <QHash>
#include <QMouseEvent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGFlatColorMaterial>
#include <QSGGeometryNode>
#include <QSGTextNode>
#include <QSGTransformNode>
#include <QSGVertexColorMaterial>
#include <QScreen>
#include <QTextLayout>
#include <QTimer>
#include <atomic>
#include <deque>
#include <mutex>
#include <thread>

constexpr int trackCount=12, clipCount=10000, spacing=120;
struct Clip { int id,group,track; int64_t start,length,offset; };
struct Move { int group; int64_t delta; };

// Groups hold one clip on each of two adjacent tracks at the same start.
struct Edit {
    std::vector<Clip> clips;
    std::array<std::vector<int>,trackCount> tracks;
    std::vector<Move> undo;
    Edit() {
        for (int g=0;g<clipCount/2;++g)
            for (int side=0;side<2;++side) {
                int id=2*g+side,track=2*(g%(trackCount/2))+side;
                clips.push_back({id,g,track,g/(trackCount/2)*int64_t(spacing),60+g*13%40,1000});
                tracks[size_t(track)].push_back(id);
            }
    }
    // Validate both linked members before changing either.
    bool allowed(Move m) const {
        for (int id:{2*m.group,2*m.group+1}) {
            auto& c=clips[size_t(id)];
            auto& lane=tracks[size_t(c.track)];
            size_t slot=size_t(m.group/(trackCount/2));
            int64_t start=c.start+m.delta;
            if (start<0) return false;
            if (slot && start<clips[size_t(lane[slot-1])].start+clips[size_t(lane[slot-1])].length) return false;
            if (slot+1<lane.size() && start+c.length>clips[size_t(lane[slot+1])].start) return false;
        }
        return true;
    }
    void shift(Move m) { for (int id:{2*m.group,2*m.group+1}) clips[size_t(id)].start+=m.delta; }
    bool commit(Move m) {
        if (!m.delta || !allowed(m)) return false;
        shift(m);
        undo.push_back(m);
        return true;
    }
    bool revert() {
        if (undo.empty()) return false;
        auto m=undo.back();
        undo.pop_back();
        m.delta=-m.delta;
        shift(m);
        return true;
    }
    uint64_t digest() const {
        uint64_t h=1469598103934665603ull;
        auto mix=[&](int64_t v){ for (int i=0;i<8;++i) { h^=uint8_t(v>>(8*i)); h*=1099511628211ull; } };
        for (auto& c:clips) for (int64_t v:{int64_t(c.id),int64_t(c.group),int64_t(c.track),c.start,c.length,c.offset}) mix(v);
        return h;
    }
};

enum Kind { Press, Drag, Release, Undo, UndoRelease, Scroll, Zoom, Scrub, Kinds };
static const char* const names[]={"press","drag","release","undo","undo-release","scroll","zoom","scrub"};
struct Sent { Kind kind; Clock::time_point at; };

class Timeline : public QQuickItem {
public:
    static constexpr double header=40, ruler=28, row=30;
    Edit edit;
    double origin=6000, zoom=.8;
    int64_t playhead=6100;
    Move live{-1,0};
    double grab=0;
    std::mutex guard;               // sent and waiting cross threads
    std::deque<Sent> sent;
    std::vector<Sent> waiting;      // handled, waiting for a synchronized frame
    int handled=0,mismatched=0;
    std::vector<double> undoMs;

    Timeline(QQuickItem* parent) : QQuickItem(parent) {
        setFlag(ItemHasContents);
        setAcceptedMouseButtons(Qt::LeftButton|Qt::RightButton);
    }
    double toX(double frame) const { return header+(frame-origin)*zoom; }
    double toFrame(double x) const { return origin+(x-header)/zoom; }
    void took(std::initializer_list<Kind> kinds) {
        std::lock_guard lock(guard);
        if (sent.empty() || std::find(kinds.begin(),kinds.end(),sent.front().kind)==kinds.end()) { ++mismatched; return; }
        waiting.push_back(sent.front());
        sent.pop_front();
        ++handled;
        update();
    }

protected:
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button()==Qt::RightButton) {
            auto t=Clock::now();
            edit.revert();
            undoMs.push_back(ms(t));
            took({Undo});
            return;
        }
        double y=e->position().y();
        if (y<ruler) { playhead=int64_t(toFrame(e->position().x())); took({Scrub}); return; }
        int track=int((y-ruler)/row);
        double frame=toFrame(e->position().x());
        live={-1,0};
        if (track>=0 && track<trackCount) {
            auto& lane=edit.tracks[size_t(track)];
            auto next=std::upper_bound(lane.begin(),lane.end(),frame,[&](double f,int id){return f<double(edit.clips[size_t(id)].start);});
            if (next!=lane.begin()) {
                auto& c=edit.clips[size_t(*--next)];
                if (frame<double(c.start+c.length)) { live={c.group,0}; grab=frame; }
            }
        }
        took({Press});
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (live.group>=0) {
            Move m{live.group,int64_t(std::lround(toFrame(e->position().x())-grab))};
            if (edit.allowed(m)) live=m;
            took({Drag});
        } else { playhead=int64_t(toFrame(e->position().x())); took({Scrub}); }
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button()==Qt::RightButton) { took({UndoRelease}); return; }
        bool dragging=live.group>=0;
        if (dragging) edit.commit(live);
        live={-1,0};
        took({dragging ? Release : Scrub});
    }
    void wheelEvent(QWheelEvent* e) override {
        double steps=e->angleDelta().y()/120.;
        if (e->position().y()<ruler) {
            double anchor=toFrame(e->position().x());
            zoom=std::clamp(zoom*std::pow(1.12,steps),.15,4.);
            origin=std::max(0.,anchor-(e->position().x()-header)/zoom);
            took({Zoom});
        } else {
            origin=std::max(0.,origin-steps*30/zoom);
            took({Scroll});
        }
    }

    struct Label : QSGTransformNode { QSGTextNode* text; };
    struct Root : QSGNode {
        QSGGeometryNode* boxes=nullptr;
        QHash<int,Label*> labels;
        std::vector<Label*> spare;
    };
    QSGNode* updatePaintNode(QSGNode* old,UpdatePaintNodeData*) override {
        auto* root=static_cast<Root*>(old);
        if (!root) {
            root=new Root;
            root->boxes=new QSGGeometryNode;
            auto* g=new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(),0);
            g->setDrawingMode(QSGGeometry::DrawTriangles);
            g->setVertexDataPattern(QSGGeometry::StreamPattern);
            root->boxes->setGeometry(g);
            root->boxes->setMaterial(new QSGVertexColorMaterial);
            root->boxes->setFlags(QSGNode::OwnsGeometry|QSGNode::OwnsMaterial);
            root->appendChildNode(root->boxes);
        }
        struct Box { float x0,y0,x1,y1; QRgb color; };
        std::vector<Box> boxes;
        auto box=[&](double x,double y,double w,double h,QRgb c) {
            x=std::max(x,0.);
            if (w>0) boxes.push_back({float(x),float(y),float(x+w),float(y+h),c});
        };
        box(0,0,width(),height(),qRgb(0x15,0x19,0x1e));
        for (int t=0;t<trackCount;++t) box(header,ruler+t*row+1,width()-header,row-2,qRgb(0x20,0x26,0x2e));
        QHash<int,QPointF> shown;
        double from=origin,to=toFrame(width());
        for (int t=0;t<trackCount;++t) {
            auto& lane=edit.tracks[size_t(t)];
            // Members of one lane never overlap, so ends are ordered too.
            auto first=std::partition_point(lane.begin(),lane.end(),[&](int id){
                auto& c=edit.clips[size_t(id)];
                return double(c.start+c.length+spacing)<from;
            });
            for (;first!=lane.end();++first) {
                auto& c=edit.clips[size_t(*first)];
                bool moving=c.group==live.group;
                double start=double(c.start+(moving ? live.delta : 0));
                if (start>to+spacing) break;
                double x=toX(start),x1=std::min(toX(start+double(c.length))-1,width()),x0=std::max(x,header);
                if (x1<=x0) continue;
                box(x0,ruler+t*row+2,x1-x0,row-4,moving ? qRgb(0xff,0xb3,0x63) : t%2 ? qRgb(0x19,0x66,0x5f):qRgb(0x30,0x59,0x81));
                if (x>=header && x1-x>36) shown.insert(c.id,{x+4,ruler+t*row+6});
            }
        }
        box(toX(double(playhead)),0,2,ruler+trackCount*row,qRgb(0xff,0xbd,0x66));
        auto* g=root->boxes->geometry();
        g->allocate(int(boxes.size())*6);
        auto* v=g->vertexDataAsColoredPoint2D();
        for (auto& b:boxes) {
            uchar r=uchar(qRed(b.color)),gr=uchar(qGreen(b.color)),bl=uchar(qBlue(b.color));
            v++->set(b.x0,b.y0,r,gr,bl,255); v++->set(b.x1,b.y0,r,gr,bl,255); v++->set(b.x0,b.y1,r,gr,bl,255);
            v++->set(b.x1,b.y0,r,gr,bl,255); v++->set(b.x1,b.y1,r,gr,bl,255); v++->set(b.x0,b.y1,r,gr,bl,255);
        }
        root->boxes->markDirty(QSGNode::DirtyGeometry);
        for (auto it=root->labels.begin();it!=root->labels.end();) {
            if (shown.contains(it.key())) { ++it; continue; }
            root->removeChildNode(it.value());
            root->spare.push_back(it.value());
            it=root->labels.erase(it);
        }
        for (auto it=shown.begin();it!=shown.end();++it) {
            auto*& label=root->labels[it.key()];
            if (!label) {
                if (root->spare.empty()) {
                    label=new Label;
                    label->text=window()->createTextNode();
                    label->text->setColor(QColor("#f1f4f7"));
                    label->appendChildNode(label->text);
                } else { label=root->spare.back(); root->spare.pop_back(); label->text->clear(); }
                QTextLayout layout(QString::number(it.key()),QFont("Segoe UI",8));
                layout.beginLayout();
                layout.createLine();
                layout.endLayout();
                label->text->addTextLayout({0,0},&layout);
                root->appendChildNode(label);
            }
            QMatrix4x4 m;
            m.translate(float(it.value().x()),float(it.value().y()));
            label->setMatrix(m);
        }
        return root;
    }
};

// Decode the UHD originals at 30 fps with their own D3D11 device.
struct Load {
    std::atomic<int> frames{0},late{0};
    std::atomic<bool> failed{false};
    std::vector<std::jthread> threads;
    void start(const char* adapter) {
        for (const char* path:{"A.mp4","B.mp4"}) threads.emplace_back([this,path,adapter](std::stop_token stop) {
            try {
                Device device;
                device.open(adapter);
                Decoder d;
                d.open(path,device.ref);
                auto due=Clock::now();
                for (int i=0;!stop.stop_requested();++i) {
                    d.at(i%d.count);
                    ++frames;
                    due+=std::chrono::microseconds(33333);
                    if (Clock::now()>due) { ++late; due=Clock::now(); }
                    std::this_thread::sleep_until(due);
                }
            } catch (const std::exception& e) { fprintf(stderr,"%s\n",e.what()); failed=true; }
        });
    }
};

// Windows also reports the real cursor to the window. Those messages are not
// part of the script and would be paired with the wrong injected event.
struct OwnInput : QAbstractNativeEventFilter {
    struct Item { UINT id; WPARAM w; LPARAM l; };
    HWND window=nullptr;
    std::mutex guard;
    std::deque<Item> expected;
    int foreign=0;
    bool nativeEventFilter(const QByteArray& type,void* raw,qintptr* result) override {
        if (type!="windows_generic_MSG") return false;     // the dispatcher reports each message too
        auto* m=static_cast<MSG*>(raw);
        bool pointer=(m->message>=WM_MOUSEFIRST && m->message<=WM_MOUSELAST) || m->message==WM_MOUSELEAVE;
        if (!window || m->hwnd!=window || !pointer) return false;
        std::lock_guard lock(guard);
        if (!expected.empty()) {
            auto& e=expected.front();
            if (e.id==m->message && e.w==m->wParam && e.l==m->lParam) { expected.pop_front(); return false; }
        }
        ++foreign;
        if (result) *result=0;
        return true;
    }
};

struct Message { Kind kind; UINT id; WPARAM w; QPointF at; bool resize=false; };

int main(int argc,char** argv) try {
    setvbuf(stdout,nullptr,_IONBF,0);
    require(argc==4,"Usage: timeline adapter|idle resize|fixed|cross label");
    std::string adapter=argv[1],label=argv[3];
    const bool resizing=std::string(argv[2])=="resize";
    // Edit on one display, navigate on the other, then undo on the first.
    const bool crossing=std::string(argv[2])=="cross";
    QGuiApplication app(argc,argv);
    QQuickWindow view;
    view.setFlags(Qt::Window|Qt::WindowDoesNotAcceptFocus);
    view.setTitle("LibreStory  |  Timeline input trial");
    view.resize(1280,420);
    auto screens=app.screens();
    for (auto* s:screens) printf("screen %dx%d dpr=%.2f refresh=%.1f\n",s->size().width(),s->size().height(),s->devicePixelRatio(),s->refreshRate());
    require(!crossing || screens.size()>1,"A second display is required");
    auto place=[&](int i) {
        auto area=screens[i]->availableGeometry();
        view.setPosition(area.x()+40,area.y()+60);
    };
    place(0);
    Timeline timeline(view.contentItem());
    timeline.setSize(QSizeF(view.size()));
    QObject::connect(&view,&QQuickWindow::widthChanged,&view,[&](int w){ timeline.setWidth(w); timeline.update(); });

    // Plan one hundred linked drags, then other input, then undo all of them.
    std::vector<Message> script;
    Edit plan;
    std::vector<int> groups;
    for (int g=0;g<clipCount/2;++g) {
        double x=timeline.toX(double(plan.clips[size_t(2*g)].start));
        if (x>60 && x+90<1000) groups.push_back(g);
    }
    require(groups.size()>=30,"Not enough visible groups");
    auto at=[&](int g,int64_t start) {
        return QPointF(timeline.toX(double(start))+12,Timeline::ruler+plan.clips[size_t(2*g)].track*Timeline::row+15);
    };
    for (int i=0;i<100;++i) {
        int g=groups[size_t(i)*7%groups.size()];
        auto start=plan.clips[size_t(2*g)].start;
        int64_t delta=start%spacing ? -(start%spacing) : 10;
        auto p=at(g,start);
        script.push_back({Press,WM_LBUTTONDOWN,MK_LBUTTON,p});
        for (int k=1;k<=6;++k) script.push_back({Drag,WM_MOUSEMOVE,MK_LBUTTON,p+QPointF(double(delta)*timeline.zoom*k/6,0)});
        script.push_back({Release,WM_LBUTTONUP,0,p+QPointF(double(delta)*timeline.zoom,0)});
        require(plan.commit({g,delta}),"Bad scripted edit");
    }
    const auto edited=plan.digest(),original=Edit().digest();
    for (int i=0;i<200;++i) script.push_back({Scroll,WM_MOUSEWHEEL,WPARAM(MAKELONG(0,(i/50)%2 ? 120:-120)),{500,200},resizing});
    for (int i=0;i<100;++i) script.push_back({Zoom,WM_MOUSEWHEEL,WPARAM(MAKELONG(0,(i/10)%2 ? -120:120)),{500,10}});
    script.push_back({Scrub,WM_LBUTTONDOWN,MK_LBUTTON,{100,10}});
    for (int i=0;i<198;++i) script.push_back({Scrub,WM_MOUSEMOVE,MK_LBUTTON,{100.+i*4,10}});
    script.push_back({Scrub,WM_LBUTTONUP,0,{892,10}});
    size_t undoFrom=script.size();
    for (int i=0;i<100;++i) {
        script.push_back({Undo,WM_RBUTTONDOWN,MK_RBUTTON,{500,200}});
        script.push_back({UndoRelease,WM_RBUTTONUP,0,{500,200}});
    }

    std::vector<Sent> synced;           // render thread only
    std::vector<std::pair<Kind,double>> latency;
    std::vector<double> gaps;
    Clock::time_point lastSwap{};
    std::atomic<bool> measuring{false};
    bool busy=false;
    QObject::connect(&view,&QQuickWindow::afterSynchronizing,&view,[&]{
        std::lock_guard lock(timeline.guard);
        synced.insert(synced.end(),timeline.waiting.begin(),timeline.waiting.end());
        timeline.waiting.clear();
    },Qt::DirectConnection);
    QObject::connect(&view,&QQuickWindow::frameSwapped,&view,[&]{
        auto now=Clock::now();
        for (auto& s:synced) latency.push_back({s.kind,std::chrono::duration<double,std::milli>(now-s.at).count()});
        // Two consecutive frames with input measure missed refreshes.
        if (measuring && busy && !synced.empty()) gaps.push_back(std::chrono::duration<double,std::milli>(now-lastSwap).count());
        busy=!synced.empty();
        lastSwap=now;
        synced.clear();
    },Qt::DirectConnection);

    Load load;
    if (adapter!="idle") load.start(adapter.c_str());
    OwnInput own;
    app.installNativeEventFilter(&own);
    int status=1;
    uint64_t middle=0;
    std::jthread injector;
    view.show();
    QTimer::singleShot(1500,&app,[&]{
        auto window=HWND(view.winId());
        double dpr=view.devicePixelRatio();
        own.window=window;
        measuring=true;
        injector=std::jthread([&,window,dpr]() mutable {
            auto due=Clock::now();
            for (size_t i=0;i<script.size();++i) {
                auto& m=script[i];
                if (i==800 || i==undoFrom) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(300));
                    if (i==800) QMetaObject::invokeMethod(&app,[&]{ middle=timeline.edit.digest(); },Qt::BlockingQueuedConnection);
                    if (crossing) {
                        QMetaObject::invokeMethod(&app,[&]{ place(i==800 ? 1:0); },Qt::BlockingQueuedConnection);
                        std::this_thread::sleep_for(std::chrono::milliseconds(700));
                        QMetaObject::invokeMethod(&app,[&]{ dpr=view.devicePixelRatio(); },Qt::BlockingQueuedConnection);
                        printf("moved dpr=%.2f\n",dpr);
                    }
                    due=Clock::now();
                }
                if (m.resize && i%4==0) QMetaObject::invokeMethod(&view,[&,i]{ view.setWidth(1280-int(i/4%12)*20); });
                POINT p{LONG(std::lround(m.at.x()*dpr)),LONG(std::lround(m.at.y()*dpr))};
                if (m.id==WM_MOUSEWHEEL) ClientToScreen(window,&p);
                {
                    std::lock_guard lock(timeline.guard);
                    timeline.sent.push_back({m.kind,Clock::now()});
                }
                {
                    std::lock_guard lock(own.guard);
                    own.expected.push_back({m.id,m.w,MAKELPARAM(p.x,p.y)});
                }
                PostMessageW(window,m.id,m.w,MAKELPARAM(p.x,p.y));
                due+=std::chrono::milliseconds(8);
                std::this_thread::sleep_until(due);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            QMetaObject::invokeMethod(&app,[&]{ status=0; app.quit(); });
        });
    });
    QTimer::singleShot(90000,&app,[&]{ app.quit(); });
    app.exec();
    if (injector.joinable()) injector.join();
    load.threads.clear();
    QObject::disconnect(&view,nullptr,&view,nullptr);
    view.hide();
    app.removeNativeEventFilter(&own);
    printf("foreign_pointer_messages=%d unseen=%zu\n",own.foreign,own.expected.size());

    std::unique_ptr<FILE,decltype(&fclose)> log(fopen(("timeline-"+label+".csv").c_str(),"wb"),fclose);
    require(log!=nullptr,"Cannot open log");
    fprintf(log.get(),"kind,ms\n");
    std::vector<double> all;
    for (auto [kind,value]:latency) { fprintf(log.get(),"%s,%.4f\n",names[kind],value); all.push_back(value); }
    for (int k=0;k<Kinds;++k) {
        std::vector<double> v;
        for (auto [kind,value]:latency) if (kind==k) v.push_back(value);
        if (!v.empty()) printf("%s n=%zu p50=%.2f p95=%.2f p99=%.2f max=%.2f\n",names[k],v.size(),percentile(v,.5),percentile(v,.95),percentile(v,.99),percentile(v,1));
    }
    double refresh=1000/view.screen()->refreshRate();
    auto missed=std::count_if(gaps.begin(),gaps.end(),[&](double g){return g>1.5*refresh;});
    bool state=middle==edited && timeline.edit.digest()==original && timeline.edit.undo.empty();
    bool complete=!status && timeline.handled==int(script.size()) && latency.size()==script.size() && !timeline.mismatched && !load.failed;
    printf("events=%zu handled=%d painted=%zu mismatched=%d dpr=%.2f refresh_ms=%.2f\n",script.size(),timeline.handled,latency.size(),timeline.mismatched,view.devicePixelRatio(),refresh);
    printf("pointer_to_swap p50=%.2f p95=%.2f p99=%.2f busy_intervals=%zu missed=%lld undo_model_p95=%.4f\n",percentile(all,.5),percentile(all,.95),percentile(all,.99),
           gaps.size(),(long long)missed,percentile(timeline.undoMs,.95));
    printf("load=%s decoded=%d late=%d state=%s\n",adapter.c_str(),load.frames.load(),load.late.load(),state ? "exact":"WRONG");
    bool budget=percentile(all,.95)<=33 && percentile(all,.99)<=50;
    printf("verdict=%s budget_33_50=%s\n",state && complete ? (budget ? "pass":"fail") : "invalid",budget ? "met":"missed");
    return state && complete ? (budget ? 0:2) : 1;
} catch(const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
