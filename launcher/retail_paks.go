package main

import (
	_ "embed"
	"encoding/json"
	"fmt"
)

// Retail RTCW pak table: size and sha256 of the official 1.41 files.  The table lives in retail_paks.json, the one
// copy shared with the browser importer (served from /play/retail_paks.json) and the Android app (an asset), so
// there is nothing to keep in sync by hand.

type retailPak struct {
	Name   string
	Size   int64
	SHA256 string
}

//go:embed retail_paks.json
var retailPaksJSON []byte

// retailPaks lists every file the launcher recognises.  retailRequired are the ones the game cannot run
// without: pak0 and mp_pak0 (the game's maps, textures, models and sounds) and mp_pak1 (the menu artwork the
// mod's own menus draw).  mp_pak2-5 are small 1.3/1.4/1.41 patch files (translated and PunkBuster menus, a
// translation config, an mp_dam spotlight shader) that the mod replaces or does not use, and the mp_pakmaps
// packs hold extra maps, so all of those are optional: copied when present and official, never demanded.
var retailPaks, retailRequired = mustParseRetailPaks(retailPaksJSON)

func parseRetailPaks(b []byte) ([]retailPak, []string, error) {
	var f struct {
		Paks []struct {
			Name     string `json:"name"`
			Size     int64  `json:"size"`
			SHA256   string `json:"sha256"`
			Required bool   `json:"required"`
		} `json:"paks"`
	}
	if err := json.Unmarshal(b, &f); err != nil {
		return nil, nil, err
	}
	if len(f.Paks) == 0 {
		return nil, nil, fmt.Errorf("no paks listed")
	}
	var paks []retailPak
	var req []string
	for _, p := range f.Paks {
		if p.Name == "" || p.Size <= 0 || len(p.SHA256) != 64 {
			return nil, nil, fmt.Errorf("bad entry %q", p.Name)
		}
		paks = append(paks, retailPak{p.Name, p.Size, p.SHA256})
		if p.Required {
			req = append(req, p.Name)
		}
	}
	return paks, req, nil
}

func mustParseRetailPaks(b []byte) ([]retailPak, []string) {
	paks, req, err := parseRetailPaks(b)
	if err != nil {
		panic("retail_paks.json: " + err.Error())
	}
	return paks, req
}
