// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <functional>
#include <QQuickItem>
#include <set>

#include "apps/desktop/editor.hpp"
#include "apps/desktop/thumbnails.hpp"
#include "apps/desktop/waveforms.hpp"

namespace librestory {

// Draws and edits the clips of the open project. Only visible clips cost time.
class Timeline : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(librestory::Editor* editor READ editor WRITE setEditor NOTIFY editorChanged)
    Q_PROPERTY(qreal origin READ origin NOTIFY viewChanged)
    Q_PROPERTY(qreal zoom READ zoom NOTIFY viewChanged)
    Q_PROPERTY(qreal rowHeight READ rowHeight CONSTANT)
    // Height of the tracks above the visible part, if they do not all fit.
    Q_PROPERTY(qreal scroll READ scroll WRITE setScroll NOTIFY scrollChanged)
    Q_PROPERTY(qint64 playhead READ playhead NOTIFY viewChanged)
    Q_PROPERTY(qreal seconds READ seconds NOTIFY viewChanged)
    Q_PROPERTY(qreal length READ length NOTIFY tracksChanged) // in seconds
    Q_PROPERTY(qreal framesPerSecond READ framesPerSecond NOTIFY viewChanged)
    // The part to export: the first frame and the one after the last. -1 if not set.
    Q_PROPERTY(qint64 markIn READ markIn NOTIFY viewChanged)
    Q_PROPERTY(qint64 markOut READ markOut NOTIFY viewChanged)
    // The frame and the name of each marker.
    Q_PROPERTY(bool canPaste READ canPaste NOTIFY selectionChanged)
    Q_PROPERTY(QVariantList markers READ markers NOTIFY tracksChanged)
    Q_PROPERTY(QStringList trackNames READ trackNames NOTIFY tracksChanged)
    // For each name: picture, locked, muted and solo.
    Q_PROPERTY(QVariantList trackStates READ trackStates NOTIFY tracksChanged)
    // Placement of the selected picture in percent. Empty for sound or no selection.
    Q_PROPERTY(QVariantMap placement READ placement NOTIFY selectionChanged)
    // Fades of the selected clip in seconds, its speed in percent, whether it is
    // reversed, and the volume of a sound in percent. Its loudness in LUFS, with this
    // volume, once the file was read.
    Q_PROPERTY(QVariantMap levels READ levels NOTIFY selectionChanged)
    // Clip, content, size in percent of the canvas height, color and box of the
    // selected text. Empty for other clips.
    Q_PROPERTY(QVariantMap text READ text NOTIFY selectionChanged)
    // Colors of the selected picture in percent. Empty for other clips.
    Q_PROPERTY(QVariantMap grade READ grade NOTIFY selectionChanged)
    // The curves of the same picture, for all colors, red, green and blue: four lists of
    // points from 0 to 1, empty for a straight line. No list for other clips.
    Q_PROPERTY(QVariantList curves READ curves NOTIFY selectionChanged)
    // Name of the file and strength in percent of the look of the selected picture. The
    // name is empty without a look, and the map for other clips.
    Q_PROPERTY(QVariantMap cube READ cube NOTIFY selectionChanged)
    // Percent for "round" and "border", and "borderColor". Empty for other clips than a
    // picture from a file.
    Q_PROPERTY(QVariantMap edge READ edge NOTIFY selectionChanged)
    // 1 if left and right of the selected picture from a file are swapped, else 0. -1 for
    // other clips.
    Q_PROPERTY(int mirrored READ mirrored WRITE setMirrored NOTIFY selectionChanged)
    // The position in Crossing of the selected picture, -1 without a crossfade.
    Q_PROPERTY(int crossing READ crossing WRITE setCrossing NOTIFY selectionChanged)
    // The position in Blend of the selected picture or text, -1 for other clips.
    Q_PROPERTY(int blend READ blend WRITE setBlend NOTIFY selectionChanged)
    // Width, height and blur of the selected cover in percent of the canvas. The blur
    // is 0 for plain black. Empty for other clips.
    Q_PROPERTY(QVariantMap cover READ cover NOTIFY selectionChanged)
    // The movement of the selected picture: how many points, whether one is at the
    // playhead, and whether the playhead is on the clip. Empty for sound or no selection.
    Q_PROPERTY(QVariantMap path READ path NOTIFY selectionChanged)
    Q_PROPERTY(QVariantMap line READ line NOTIFY selectionChanged)
    // True if an empty part of a track is selected.
    // Their `count`, whether the user picked `several`, and whether they are `linkable`,
    // or `linked` and can be separated. The `name` of the last one, and whether it has a
    // `partner`, a linked sound for a picture or the other way round.
    Q_PROPERTY(QVariantMap selection READ selection NOTIFY selectionChanged)
    Q_PROPERTY(bool gapSelected READ gapSelected NOTIFY selectionChanged)
    // No new thumbnails are read meanwhile.
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY playingChanged)

public:
    explicit Timeline(QQuickItem* parent = nullptr);

    Editor* editor() const { return editor_; }
    void setEditor(Editor*);
    qreal origin() const { return origin_; }
    qreal zoom() const { return zoom_; }
    qreal rowHeight() const { return row; }
    qreal scroll() const { return scroll_; }
    void setScroll(qreal);
    qint64 playhead() const { return playhead_; }
    qreal framesPerSecond() const;
    qreal seconds() const { return static_cast<qreal>(playhead_) / framesPerSecond(); }
    QStringList trackNames() const;
    QVariantList trackStates() const;
    qint64 markIn() const { return markIn_; }
    qint64 markOut() const { return markOut_; }
    QVariantList markers() const;
    ClipId selected() const { return selected_; }
    // Where the drag holds on to something, or -1.
    qint64 snapped() const { return snapped_.value_or(-1); }
    const Waveforms& waveforms() const { return waveforms_; }
    Thumbnails& thumbnails() { return thumbnails_; }
    qreal length() const;
    // The moment that stands for a whole file of the project, if it is there.
    std::optional<Thumbnails::Key> thumbnailOf(const QString& file) const;
    bool playing() const { return playing_; }
    void setPlaying(bool);
    bool gapSelected() const { return chosenGap().has_value(); }
    QVariantMap placement() const;
    QVariantMap levels() const;
    QVariantMap text() const;
    QVariantMap cover() const;
    QVariantMap grade() const;
    QVariantMap path() const;
    QVariantMap line() const;
    QVariantMap selection() const;
    QPointF position(std::int64_t frame, std::size_t track) const;

    // Scrolls as little as possible to show a whole line.
    Q_INVOKABLE void reveal(int line);
    // Selects what is at a place, a clip or a gap, and moves the playhead there. A clip
    // that is one of several selected ones leaves the others selected.
    Q_INVOKABLE void pick(qreal x, qreal y);
    // Selects the clip or the gap under the playhead, on the selected line if that is
    // not selected yet, or on the nearest line above (-1) or below (1) that has one.
    // With `add`, what was selected before stays selected.
    Q_INVOKABLE void pickLine(int direction, bool add = false);
    // Every clip that starts at a frame or later, except on locked tracks.
    Q_INVOKABLE void selectFrom(qint64 frame);
    // Links the selected clips, or undoes their links.
    Q_INVOKABLE void link(bool linked);
    // Moves the selected clips, with those linked to them.
    Q_INVOKABLE void moveSelected(qint64 frames);
    // To the next track of the same kind above (-1) or below (1).
    Q_INVOKABLE void moveSelectedLine(int direction);
    // Brings the start or the end of the selected clip to the playhead, as far as its
    // file and its neighbors allow.
    Q_INVOKABLE void trimToPlayhead(bool head);
    // Moves the nearest cut between the selected clip and one that touches it to the
    // playhead, as far as both files allow. Nothing else moves.
    Q_INVOKABLE void rollToPlayhead();
    // Moves the selected clip between the two that touch it, which give way as far as
    // their files allow. Nothing else moves.
    Q_INVOKABLE void slideSelected(qint64 frames);
    // Shows a later part of the file, or an earlier one, at the same place.
    Q_INVOKABLE void slipSelected(qint64 frames);
    // The next place where a clip starts or ends, or the one before.
    Q_INVOKABLE void goToEdit(int direction);
    Q_INVOKABLE void goToEnd();
    // The playhead stays in place if it is visible.
    Q_INVOKABLE void zoomBy(qreal steps);
    // Shows the whole edit.
    Q_INVOKABLE void zoomToFit();
    Q_INVOKABLE void splitAtPlayhead();
    // Shows the picture at the playhead for two seconds before the clip goes on.
    Q_INVOKABLE void freezeAtPlayhead();
    // Turns one value of trackStates() on or off.
    Q_INVOKABLE void toggleTrack(int line, const QString& field);
    // Marks the playhead. The frame under it is part of the range. A mark on the
    // wrong side of the other one replaces both.
    Q_INVOKABLE void setMarkIn();
    Q_INVOKABLE void setMarkOut();
    Q_INVOKABLE void clearMarks();
    // Adds a marker at the playhead or removes the one that is there.
    Q_INVOKABLE void toggleMarker();
    Q_INVOKABLE void nameMarker(qint64 frame, const QString& name);
    // The next marker or, with a negative direction, the one before the playhead.
    Q_INVOKABLE void goToMarker(int direction);
    // The `text` of the named markers for a video description, and whether it is
    // `complete` for YouTube. See Chapters.
    Q_INVOKABLE QVariantMap chapters() const;
    // Leaves a gap, or closes it by moving back what follows on the same tracks. A
    // selected gap is always closed.
    Q_INVOKABLE void removeSelected(bool close = false);
    // One value of placement(), exact to a tenth of a percent.
    Q_INVOKABLE void place(const QString& field, double percent);
    // Three values of placement() in one edit, for the mouse.
    Q_INVOKABLE void placeAt(double x, double y, double scale);
    // One value of levels(). A fade is cut to the room that the other one leaves. A low
    // cut and an even level go to all parts of the same recording on the track.
    Q_INVOKABLE void setLevel(const QString& field, double value);
    // One value of text(), levels(), grade(), cover() or placement(), whichever has it.
    Q_INVOKABLE void set(const QString& field, double value);
    // The same during a drag. Each step replaces the one before, so one undo takes the
    // whole drag back.
    Q_INVOKABLE void adjust(const QString& field, double value, bool first);
    // Selects the partner, see selection().
    Q_INVOKABLE void pickPartner();
    // Gives the selected sound the volume that brings its loudness to a target in LUFS.
    // All parts of the same recording on the track count together and get one volume.
    Q_INVOKABLE void setLoudness(double target);
    // Shows the parts of the selected sound, or of the one linked to the selected
    // picture, that stay below a level in dB for some seconds. The margin before and
    // after them stays. Returns `count` and `seconds`, or `problem`.
    Q_INVOKABLE QVariantMap findSilences(double level, double shortest, double margin);
    // Cuts the parts that are shown, as one edit.
    Q_INVOKABLE void cutSilences();
    Q_INVOKABLE void forgetSilences();
    // Remembers the selected clips, with what is linked to them, until another project opens.
    Q_INVOKABLE void copySelected();
    Q_INVOKABLE void cutSelected();
    // Adds them at the playhead, selects them and goes to their end. See Editor::paste().
    Q_INVOKABLE void paste();
    // Gives the selected clips the settings of the copied ones instead. See styled().
    Q_INVOKABLE void pasteSettings();
    bool canPaste() const { return !copies_.empty(); }
    // Adds a text at the playhead and selects it.
    Q_INVOKABLE void addText();
    // One value of text(). What was typed belongs to the clip that was selected then.
    Q_INVOKABLE void setText(const QString& field, const QVariant& value);
    // Gives the other texts on the track the look and the place of the selected one.
    Q_INVOKABLE void styleTrack();
    // Every part of the selected recording on the track goes where this one is.
    Q_INVOKABLE void placeParts();
    // The same for a blurred rectangle.
    Q_INVOKABLE void addCover();
    Q_INVOKABLE void setCover(const QString& field, double percent);
    // One value of grade(), for every part of this recording on the track.
    QVariantMap edge() const;
    Q_INVOKABLE void setEdge(const QString& field, const QVariant& value);
    // Hides more on the longer side until what is left is a square. The size is that of
    // the whole picture, in any unit.
    void square(double width, double height);
    int mirrored() const;
    void setMirrored(int);
    int crossing() const;
    void setCrossing(int);
    int blend() const;
    void setBlend(int);
    // One of the curves, for the same parts. The next steps of a drag after a first one
    // replace it, so that the drag is one edit.
    QVariantList curves() const;
    Q_INVOKABLE void setCurve(int which, const QVariantList& points, bool first = true);
    // Colors from a .cube file, for the same parts. Zero percent takes the look away.
    QVariantMap cube() const;
    Q_INVOKABLE void addLook(const QUrl& file);
    Q_INVOKABLE void setLook(double percent);
    Q_INVOKABLE void setGrade(const QString& field, double percent);
    // Place and size of the selected cover in one edit, for the mouse.
    Q_INVOKABLE void coverAt(double x, double y, double width, double height);
    // With a path, each change of place or size makes a point at the playhead. Without
    // one, the clip keeps the look that it has there.
    Q_INVOKABLE void setMoving(bool);
    // The same for the volume of a sound. The level "here" is that of the playhead.
    Q_INVOKABLE void setVarying(bool);
    Q_INVOKABLE void removePoint();
    // Whether the movement starts and stops gently at every point.
    Q_INVOKABLE void setSmooth(bool);
    // The next point or, with a negative direction, the one before the playhead.
    Q_INVOKABLE void goToPoint(int direction);
    Q_INVOKABLE void write(qlonglong clip, const QString& content);
    // Also of the linked clips, which keep their sync.
    Q_INVOKABLE void setKeepPitch(bool); // of the selected sound at another speed
    Q_INVOKABLE void setReversed(bool);
    // Placement, volume and fades, not the speed.
    Q_INVOKABLE void resetSelected();
    Q_INVOKABLE void step(qint64 frames);
    Q_INVOKABLE void goTo(qint64 frame);
    // Goes to a time such as "75", "1:15.5" or "1:02:03", or to a frame such as "120f".
    // With a sign it counts from the playhead. Stops at the end of the edit. False and a
    // message if this is not a time.
    Q_INVOKABLE bool goToTime(const QString& text);

Q_SIGNALS:
    void editorChanged();
    void viewChanged();
    void scrollChanged();
    void tracksChanged();
    void selectionChanged();
    void playingChanged();

protected:
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseUngrabEvent() override;
    void hoverMoveEvent(QHoverEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void geometryChange(const QRectF&, const QRectF&) override;
    QSGNode* updatePaintNode(QSGNode*, UpdatePaintNodeData*) override;

private:
    void select(ClipId);
    bool ramp(const Rational& from, const Rational& to, std::optional<bool> keepPitch); // of the selected clip
    void color(const Grade&); // for the same parts
    void step(bool first, const std::function<void()>& edit); // see adjust()
    void wear(const Look&); // for every part of the selected recording on the track
    static constexpr qreal row = 44;
    static constexpr qreal grip = 6; // pixels at the edge of a clip that trim it
    static constexpr qreal pull = 8; // pixels from which a dragged edge jumps to another one
    static constexpr qreal knob = 8; // side of the handles that change the fades
    enum class Edge { None, Head, Tail, FadeIn, FadeOut, Point };
    struct Hit {
        std::size_t track;
        Clip clip;
    };
    // Track index of each line: pictures with the topmost layer first, then sound.
    static std::vector<std::size_t> lines(const Sequence&);
    std::int64_t frameAt(qreal x) const;
    std::optional<Hit> chosen() const;
    // The parts of the recording that the selected sound belongs to, on its track.
    std::vector<ClipId> takes() const;
    // How loud they are together at a volume of 100 %.
    std::optional<double> takesLoudness(bool leveled = true) const;
    // The selected clip as it looks at the playhead, or at its nearest frame.
    std::optional<Clip> look() const;
    bool onSelected() const; // the playhead
    bool vary(std::vector<VolumePoint>);
    // Changes the whole clip or, with a path, its look at the playhead.
    bool shape(const Placement&, const Cover&);
    struct Gap {
        std::size_t track;
        Range frames;
    };
    std::optional<Gap> chosenGap() const;
    std::optional<std::size_t> trackAt(qreal y) const;
    std::optional<std::size_t> dropTrack(qreal y) const;
    std::optional<Hit> hit(QPointF) const;
    Edge edgeAt(const Clip&, QPointF) const;
    // Handle of a fade, inside its line. Empty if the clip is too narrow for it.
    QRectF handle(const Clip&, Edge) const;
    // The moments in the file of the points of a clip, of its movement or of its volume.
    static std::vector<Rational> moments(const Clip&);
    // The point of the selected clip at a place of the view.
    std::optional<std::size_t> pointAt(const Clip&, QPointF) const;
    // The drag of a point, up to the next one or the end of the clip.
    std::int64_t movable(const Clip&, std::int64_t delta) const;
    void movePoint(std::int64_t delta);
    // The drag of a handle, as far as the clip and its other fade allow.
    std::int64_t fadable(const Clip&, std::int64_t delta) const;
    // The drag of an edge, as far as the neighbors and the file of the clip allow. In a
    // roll the neighbor gives way.
    std::int64_t trimmable(const Hit&, std::int64_t delta, Edge, bool roll = false) const;
    // A cut between two clips that touch, and what is linked to them.
    struct Cut {
        ClipId left, right;
        LinkId leftLink, rightLink;
        std::int64_t frame;
        bool before(const Clip& c) const { return c.id == left || (leftLink && c.link == leftLink); }
        bool after(const Clip& c) const { return c.id == right || (rightLink && c.link == rightLink); }
    };
    std::optional<Cut> cutAt(const Hit&, Edge) const;
    std::int64_t rollable(const Cut&, std::int64_t delta) const;
    // How far the files of the selected clip and its links reach. Positive is later.
    std::int64_t slippable(std::int64_t frames) const;
    // The same for all clips that follow, because linked ones are trimmed together.
    std::int64_t trimmableTogether(std::int64_t delta) const;
    // Whether this is the selected clip or linked to it.
    bool linked(const Clip& clip) const { return clip.id == selected_ || (selectedLink_ && clip.link == selectedLink_); }
    // The same for all selected clips. The drag of one takes them along.
    bool follows(const Clip& clip) const { return linked(clip) || others_.contains(clip.id.value) || (clip.link && otherLinks_.contains(clip.link.value)); }
    // Makes this the selected clip. With `add`, the one before is one of the others.
    void choose(const Clip&, bool add);
    void toggle(const Clip&);
    // Forgets the others that are gone, and finds the links of the rest.
    void refreshOthers();
    std::vector<ClipId> others() const;
    // The drag that brings an edge to the nearest one of another clip, the playhead,
    // a mark or the start. Without one in reach, the same drag.
    std::int64_t snap(std::int64_t delta);
    void setPlayhead(std::int64_t);
    std::int64_t shownCrossfade(std::size_t track, const Clip&) const;
    void setView(qreal origin, qreal zoom);
    void revealSelected();
    void refresh();
    // Asks for the shapes of the sounds that are used.
    void listen();
    // Highest level of a sound clip between two frames of the sequence, from 0 to 1.
    double loudness(const Sequence&, const Clip&, double from, double to, double factor = 1) const;

    Editor* editor_ = nullptr;
    qreal origin_ = 0; // first visible frame
    qreal zoom_ = 1;   // pixels per frame
    qreal scroll_ = 0;
    std::int64_t playhead_ = 0;
    std::int64_t markIn_ = -1, markOut_ = -1;
    ClipId silent_; // the clip that has the silences
    LinkId silentLink_;
    std::vector<Range> silences_;
    std::uint64_t project_ = 0; // that the marks belong to
    ClipId selected_;
    LinkId selectedLink_;
    std::set<std::uint64_t> others_, otherLinks_; // more selected clips, and what they are linked to
    bool single_ = false; // a click without a drag selects only its clip
    std::vector<std::pair<TrackId, Clip>> copies_;
    TrackId gapTrack_; // of the selected gap, which is the one around gapFrame_
    std::int64_t gapFrame_ = 0;
    std::optional<QPointF> grabbed_; // where the drag of the selected clip began
    std::int64_t drag_ = 0;
    std::optional<std::int64_t> snapped_;   // frame that the drag holds on to
    std::optional<std::int64_t> beforeGrab_; // playhead, which a drag puts back
    Edge edge_ = Edge::None; // or fade that the drag changes, or the whole clip
    std::size_t point_ = 0;  // that is dragged, among moments()
    std::optional<Cut> cut_; // that the drag of an edge rolls
    bool slip_ = false;      // the drag moves the content of the clip
    std::optional<std::size_t> dragTrack_; // where the selected clip would go, if not its own track
    std::map<AssetId, std::shared_ptr<const Waveforms::Shape>> shapes_;
    Waveforms waveforms_;
    // What a clip shows: its file or its words. Empty if there is nothing to say.
    QString label(const Sequence&, const Clip&) const;
    struct Tile {
        QRectF rect, source;
        QImage image;
    };
    // The pictures along a clip, inside a frame. Adds what is still to be read.
    void film(const Sequence&, const Clip&, const QRectF& frame, qreal shift, std::vector<Tile>&, std::vector<Thumbnails::Key>& wanted) const;
    std::optional<Clip> partner() const;
    std::vector<Clip> recording() const;
    std::optional<std::uint64_t> adjusted_; // the revision after the last step of adjust()
    void poster(); // gives the editor a picture for the list of projects
    bool posted_ = false;
    bool playing_ = false;
    Thumbnails thumbnails_;
};

} // namespace librestory
