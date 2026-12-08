#pragma once
#include <juce_data_structures/juce_data_structures.h>

// User preferences: shared by every SECTOR-9 instance, saved in the user's settings folder
// (Windows: %APPDATA%\SECTOR-9\SECTOR-9.settings), never in a project.
//
// Kept in a juce::PropertySet and written here, in juce::PropertiesFile's XML format (<PROPERTIES> with
// <VALUE name= val=/>), not in a juce::PropertiesFile: that one is a juce::Timer, and a Timer in this
// static (alive as long as the DLL) keeps JUCE's timer thread object alive past JUCE's shutdown. When the
// plugin was then used again before its DLL was unloaded (a host keeps it loaded, or reloads it at once),
// that thread was restarted with nothing to stop it: the DLL could no longer unload, and the host hung
// when quitting (destroying this static waited forever for the thread Windows had already ended).
// Sector9HostTest step 10 checks the DLL unloads.
class Prefs
{
public:
    static Prefs& get() { static Prefs p; return p; }
    // Tests: read and write this file instead of the user's preferences.
    static void useFile (const juce::File& f) { get().open (f); }

    juce::StringArray crateFolders() const   { juce::StringArray a; a.addTokens (values.getValue ("crates"), "\n", {}); a.removeEmptyStrings(); return a; }
    void setCrateFolders (const juce::StringArray& a) { set ("crates", a.joinIntoString ("\n")); }
    bool mountCratesOnOpen() const           { return values.getBoolValue ("mountCrates", true); }
    void setMountCratesOnOpen (bool b)       { set ("mountCrates", b ? "1" : "0"); }
    juce::File printFolder (const juce::File& fallback) const
    {
        const auto p = values.getValue ("printFolder");
        return p.isNotEmpty() ? juce::File (p) : fallback;
    }
    void setPrintFolder (const juce::File& f) { set ("printFolder", f.getFullPathName()); }
    bool autoAudition() const                { return values.getBoolValue ("autoAudition", false); }     // LIBRARY: play on select
    void setAutoAudition (bool b)            { set ("autoAudition", b ? "1" : "0"); }
    int startMachine() const                 { return values.getIntValue ("startMachine", -1); }    // -1 = the plugin default
    void setStartMachine (int m)             { set ("startMachine", juce::String (m)); }
    // SECTOR-9's own preferences back to their defaults. The standalone app keeps its audio and MIDI
    // setup and window position in the same file: those stay.
    void reset()                             { for (auto* k : ownKeys) set (k, {}, true); }

private:
    // SECTOR9_PREFS_FILE: a host test (Sector9HostTest) loads the built plugin with this set, so it never
    // reads or writes the user's own preferences.
    Prefs()
    {
        const auto f = juce::SystemStats::getEnvironmentVariable ("SECTOR9_PREFS_FILE", {});
        open (f.isNotEmpty() ? juce::File (f) : options().getDefaultFile());
    }
    static juce::PropertiesFile::Options options()
    {
        juce::PropertiesFile::Options o;
        o.applicationName = "SECTOR-9";
        o.folderName = "SECTOR-9";
        o.filenameSuffix = ".settings";
        o.osxLibrarySubFolder = "Application Support";
        return o;
    }
    static constexpr const char* ownKeys[] = { "crates", "mountCrates", "printFolder", "autoAudition", "startMachine" };

    // Read as juce::PropertiesFile reads: a value is its val attribute, or its child element as XML text
    // (the standalone app's audioSetup).
    void open (const juce::File& f)
    {
        file = f;
        values.clear();
        if (auto xml = juce::parseXMLIfTagMatches (file, "PROPERTIES"))
            for (auto* e : xml->getChildWithTagNameIterator ("VALUE"))
                if (const auto name = e->getStringAttribute ("name"); name.isNotEmpty())
                    values.setValue (name, e->getFirstChildElement() != nullptr
                                               ? e->getFirstChildElement()->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader())
                                               : e->getStringAttribute ("val"));
    }
    // One value changed (or removed): the file is read again first, so whatever else wrote to it since
    // (the standalone app, another SECTOR-9 process) is kept; then written whole, as PropertiesFile does.
    void set (const juce::String& key, const juce::String& value, bool remove = false)
    {
        open (file);
        if (remove) values.removeValue (key);
        else        values.setValue (key, value);
        juce::XmlElement xml ("PROPERTIES");
        const auto& all = values.getAllProperties();
        for (int i = 0; i < all.size(); ++i)
        {
            auto* e = xml.createNewChildElement ("VALUE");
            e->setAttribute ("name", all.getAllKeys()[i]);
            if (auto child = all.getAllValues()[i].startsWithChar ('<') ? juce::parseXML (all.getAllValues()[i]) : nullptr)
                e->addChildElement (child.release());
            else
                e->setAttribute ("val", all.getAllValues()[i]);
        }
        if (! file.getParentDirectory().createDirectory()) return;
        juce::TemporaryFile temp (file);
        if (xml.writeTo (temp.getFile()))
            temp.overwriteTargetFileWithTemporary();
    }
    juce::File file;
    juce::PropertySet values;
};
