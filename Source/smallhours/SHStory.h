// Small Hours prototype - story mode: real roads by day, one chapter each (ASHRouteRoad builds the road
// from Content/Routes/<Route>.shroute). The sun stands where it really would on that day at that time.
#pragma once

#include "CoreMinimal.h"

struct FSHChapter
{
	FString Route;         // Content/Routes/<Route>.shroute
	FString Number;        // "CHAPTER ONE"
	FString Title;
	FString Where;         // the road, the place, the season and the time of day
	FString Text;          // the title card
	FString Outro;         // the finish card
	FString From, To;      // the two ends of the drive
	int32 DayOfYear = 172;
	float LocalHours = 12.f;
	float UtcOffset = 7.f;  // hours to add to local time for UTC (Pacific daylight time)
	float Haze = 0.2f;      // 0 clear .. 1 thick
	bool bClouds = true;
	bool bLights = false;   // headlights on (the sun is down)
	float ExposureOffset = 0.f;   // EV: bright country (pale sandstone, snow) needs less
	int32 Difficulty = 3;   // 1 (wide, gentle, clear) .. 10: how hard the drive is
	// Weather (0 none .. 1 the most): a grey sky that takes the sun's shadows, steady rain, fog on the road, fog
	// lying in the valleys below it (its top, m above the sea), and storm waves breaking over the road.
	float Overcast = 0.f;
	float Rain = 0.f;
	float Fog = 0.f;
	float ValleyFog = 0.f;
	float ValleyFogTop = 0.f;
	float Surf = 0.f;
	// The leaves: 0 summer green .. 1 the height of autumn; the two colours they turn (linear).
	float Autumn = 0.f;
	/** Traffic keeps left; the car is right-hand drive. */
	bool bKeepLeft = false;
	// The leaves' two autumn tints (overlays: 0.5 grey leaves a colour be, more brightens it, less darkens it).
	FLinearColor AutumnA = FLinearColor(0.85f, 0.42f, 0.03f), AutumnB = FLinearColor(0.70f, 0.09f, 0.03f);
};

namespace SHStory
{
	inline const TArray<FSHChapter>& Chapters()
	{
		static TArray<FSHChapter> List;
		if (List.Num() == 0)
		{
			FSHChapter A;
			A.Route = TEXT("bigsur");
			A.Number = TEXT("CHAPTER ONE");
			A.Title = TEXT("The Coast Road");
			A.Where = TEXT("Highway 1, the Cabrillo Highway  ·  Big Sur, California  ·  September, late afternoon");
			A.Text = TEXT("Rocky Point to Point Sur: seven and a half miles of Highway 1 on the edge of the continent.\n"
				"The fog has stayed out at sea for once, and there is nowhere to be until dark.\n"
				"Two old concrete arches over the canyons, then the long climb to Hurricane Point.");
			A.Outro = TEXT("The light at Point Sur will be on soon. Out on the water, the fog is waiting for night.");
			A.From = TEXT("Rocky Point");
			A.To = TEXT("Point Sur");
			A.DayOfYear = 263;      // 20 September
			A.LocalHours = 17.6f;   // 5:36 pm
			A.Haze = 0.45f;
			A.bClouds = false;
			A.Difficulty = 3;
			List.Add(A);

			FSHChapter B;
			B.Route = TEXT("tahoe");
			B.Number = TEXT("CHAPTER TWO");
			B.Title = TEXT("The East Shore");
			B.Where = TEXT("State Route 28  ·  Lake Tahoe, Nevada  ·  July, mid-morning");
			B.Text = TEXT("Incline Village to Secret Harbor: five and a half miles along the Nevada shore, six thousand feet up.\n"
				"Granite, Jeffrey pine, and water so clear the boulders show twenty feet down.\n"
				"Sand Harbor will be full by noon. Keep your eyes on the road, if you can.");
			B.Outro = TEXT("Below the road the lake goes on being impossibly blue.");
			B.From = TEXT("Incline Village");
			B.To = TEXT("Secret Harbor");
			B.DayOfYear = 195;      // 14 July
			B.LocalHours = 10.25f;  // 10:15 am
			B.Haze = 0.12f;
			B.bClouds = true;
			B.Difficulty = 2;
			List.Add(B);

			FSHChapter C;
			C.Route = TEXT("hogback");
			C.Number = TEXT("CHAPTER THREE");
			C.Title = TEXT("The Hogback");
			C.Where = TEXT("Utah Scenic Byway 12  ·  Grand Staircase-Escalante, Utah  ·  October, late afternoon");
			C.Text = TEXT("Down to the Escalante River, past Calf Creek, and up onto the Hogback:\n"
				"seven miles of slickrock, cottonwoods going gold, and a road along the top of a ridge\n"
				"with a drop of hundreds of feet on both sides and no shoulder to speak of.");
			C.Outro = TEXT("The sandstone has gone orange behind you. Boulder is up the road, and the night after that.");
			C.From = TEXT("Lookout Escalante");
			C.To = TEXT("Haymaker Bench");
			C.DayOfYear = 290;      // 17 October
			C.LocalHours = 16.9f;   // 4:54 pm
			C.UtcOffset = 6.f;      // mountain daylight time
			C.Haze = 0.12f;
			C.bClouds = false;
			C.ExposureOffset = -0.35f;
			C.Difficulty = 4;
			List.Add(C);

			FSHChapter D;
			D.Route = TEXT("gtts");
			D.Number = TEXT("CHAPTER FOUR");
			D.Title = TEXT("Going-to-the-Sun");
			D.Where = TEXT("Going-to-the-Sun Road  ·  Glacier National Park, Montana  ·  July, early morning");
			D.Text = TEXT("Up the McDonald valley, round the Loop and along the Garden Wall to Logan Pass: nine miles, half a mile up.\n"
				"One tunnel, one hairpin, a low stone wall on the edge, and nothing past it.\n"
				"The Weeping Wall is running. Mind the wipers.");
			D.Outro = TEXT("Logan Pass, 6,646 feet: the Continental Divide. Every drop of rain falls one way or the other from here.");
			D.From = TEXT("McDonald Valley");
			D.To = TEXT("Logan Pass");
			D.DayOfYear = 199;      // 18 July
			D.LocalHours = 8.6f;    // 8:36 am
			D.UtcOffset = 6.f;
			D.Haze = 0.1f;
			D.bClouds = true;
			D.Difficulty = 4;
			List.Add(D);

			FSHChapter E;
			E.Route = TEXT("trollstigen");
			E.Number = TEXT("CHAPTER FIVE");
			E.Title = TEXT("Trollstigen");
			E.Where = TEXT("Fylkesvei 63  ·  Isterdalen, Norway  ·  June, a quarter past one in the morning");
			E.Text = TEXT("Up the Troll's Ladder: eleven hairpins stacked on a wall of rock, Stigfossen falling beside them.\n"
				"It is midsummer and the sun has gone just under the mountains to the north. It will not get dark.\n"
				"Headlights on anyway. Nobody else is awake.");
			E.Outro = TEXT("The sun is under the mountains to the north. In two hours it will come back up.");
			E.From = TEXT("Isterdalen");
			E.To = TEXT("Trollstigen");
			E.DayOfYear = 172;      // 21 June
			E.LocalHours = 1.25f;   // 1:15 am
			E.UtcOffset = -2.f;     // central European summer time
			E.Haze = 0.15f;
			E.bClouds = false;
			E.bLights = true;
			E.Difficulty = 6;
			List.Add(E);

			FSHChapter F;
			F.Route = TEXT("icefields");
			F.Number = TEXT("CHAPTER SIX");
			F.Title = TEXT("The Icefields Parkway");
			F.Where = TEXT("Highway 93  ·  Banff and Jasper, Alberta  ·  September, mid-morning");
			F.Text = TEXT("Up the Big Hill, round the Big Bend and over Sunwapta Pass: eleven miles of wide road through the Rockies.\n"
				"It snowed on the peaks last night. The willows on the flats have gone gold.\n"
				"At the far end, the Athabasca Glacier comes down off the Columbia Icefield almost to the road.");
			F.Outro = TEXT("The Athabasca Glacier, across the flats. It reached the road a hundred years ago.");
			F.From = TEXT("The Big Hill");
			F.To = TEXT("Columbia Icefield");
			F.DayOfYear = 262;      // 19 September
			F.LocalHours = 10.4f;   // 10:24 am
			F.UtcOffset = 6.f;      // mountain daylight time
			F.Haze = 0.08f;
			F.bClouds = true;
			F.ExposureOffset = -0.15f;
			F.Difficulty = 1;
			F.Autumn = 0.85f;       // aspen, willow and dwarf birch gone gold
			F.AutumnA = FLinearColor(0.80f, 0.64f, 0.05f);
			F.AutumnB = FLinearColor(0.72f, 0.50f, 0.05f);
			List.Add(F);

			FSHChapter G;
			G.Route = TEXT("blueridge");
			G.Number = TEXT("CHAPTER SEVEN");
			G.Title = TEXT("The Blue Ridge");
			G.Where = TEXT("Blue Ridge Parkway  ·  Grandfather Mountain, North Carolina  ·  October, early morning");
			G.Text = TEXT("Round the shoulder of Grandfather Mountain at forty-five miles an hour, and out over the Linn Cove Viaduct.\n"
				"The leaves are turning. The night's fog is still lying in the hollows below the road,\n"
				"and the ridges stand out of it one behind another, each one paler than the last.");
			G.Outro = TEXT("The fog in the valleys is burning off. By noon the Parkway will be bumper to bumper with leaf-peepers.");
			G.From = TEXT("Boone Fork");
			G.To = TEXT("Grandfather Mountain");
			G.DayOfYear = 291;      // 18 October
			G.LocalHours = 8.6f;    // 8:36 am
			G.UtcOffset = 4.f;      // eastern daylight time
			G.Haze = 0.35f;
			G.bClouds = false;
			G.Difficulty = 2;
			G.Fog = 0.f;      // clear on the ridge; the fog is all below
			G.ValleyFog = 1.f;
			G.ValleyFogTop = 1000.f;
			G.Autumn = 1.f;         // red maple, sugar maple, hickory, oak
			G.AutumnA = FLinearColor(0.85f, 0.42f, 0.03f);   // sugar maple and hickory: orange and gold
			G.AutumnB = FLinearColor(0.70f, 0.09f, 0.03f);   // red maple, sourwood, dogwood
			List.Add(G);

			FSHChapter H;
			H.Route = TEXT("columbia");
			H.Number = TEXT("CHAPTER EIGHT");
			H.Title = TEXT("The Waterfall Highway");
			H.Where = TEXT("Historic Columbia River Highway  ·  the Columbia River Gorge, Oregon  ·  November, early afternoon, rain");
			H.Text = TEXT("From Vista House on Crown Point down the old highway to Multnomah Falls: eight miles of 1915 road,\n"
				"stone walls, little arched bridges, moss on everything, and a waterfall round every other bend.\n"
				"It has been raining since October. The falls are running high.");
			H.Outro = TEXT("Multnomah Falls, six hundred and twenty feet, in two drops. The spray reaches the road.");
			H.From = TEXT("Crown Point");
			H.To = TEXT("Multnomah Falls");
			H.DayOfYear = 314;      // 10 November
			H.LocalHours = 13.5f;   // 1:30 pm
			H.UtcOffset = 8.f;      // Pacific standard time
			H.Haze = 0.55f;
			H.bClouds = false;
			H.Difficulty = 2;
			H.Overcast = 1.f;
			H.Rain = 0.55f;
			H.Fog = 0.1f;
			H.Autumn = 0.7f;        // bigleaf maple, yellow; alder, still half green
			H.AutumnA = FLinearColor(0.76f, 0.64f, 0.08f);
			H.AutumnB = FLinearColor(0.62f, 0.46f, 0.08f);
			List.Add(H);

			FSHChapter I;
			I.Route = TEXT("atlantic");
			I.Number = TEXT("CHAPTER NINE");
			I.Title = TEXT("The Atlantic Road");
			I.Where = TEXT("Atlanterhavsvegen  ·  Averøy, Norway  ·  October, afternoon, a gale from the west");
			I.Text = TEXT("Five and a half miles from island to island across the skerries, on eight bridges and the causeways between.\n"
				"A storm is coming in off the Norwegian Sea. The waves are breaking over the road.\n"
				"Storseisundet is the one that climbs into the sky and turns at the top. Keep going.");
			I.Outro = TEXT("Vevang. Behind you the sea is still coming over the causeways.");
			I.From = TEXT("Kårvåg");
			I.To = TEXT("Vevang");
			I.DayOfYear = 290;      // 17 October
			I.LocalHours = 15.25f;  // 3:15 pm
			I.UtcOffset = -2.f;     // central European summer time
			I.Haze = 0.6f;
			I.bClouds = false;
			I.Difficulty = 3;
			I.Overcast = 1.f;
			I.Rain = 0.7f;
			I.Surf = 1.f;
			List.Add(I);

			FSHChapter J;
			J.Route = TEXT("chapmans");
			J.Number = TEXT("CHAPTER TEN");
			J.Title = TEXT("Chapman's Peak");
			J.Where = TEXT("Chapman's Peak Drive  ·  Cape Peninsula, South Africa  ·  March, evening  ·  keep left");
			J.Text = TEXT("Hout Bay to Noordhoek, cut into the face of the mountain by convict labour between 1915 and 1922.\n"
				"A hundred and fourteen bends, the Atlantic straight down on your right, and rock galleries where the cliff falls.\n"
				"This is South Africa. Keep left; the wheel is on the right.");
			J.Outro = TEXT("Noordhoek. Below, the long white beach, and the sun going down into the Atlantic.");
			J.From = TEXT("Hout Bay");
			J.To = TEXT("Noordhoek");
			J.DayOfYear = 74;       // 15 March
			J.LocalHours = 18.1f;   // 6:06 pm
			J.UtcOffset = -2.f;     // South African standard time
			J.Haze = 0.25f;
			J.bClouds = false;
			J.Difficulty = 3;
			J.bKeepLeft = true;
			J.Autumn = 0.8f;        // not autumn: the fynbos is grey-green and olive, not the leaf's fresh green
			J.AutumnA = FLinearColor(0.58f, 0.52f, 0.50f);
			J.AutumnB = FLinearColor(0.62f, 0.54f, 0.42f);
			List.Add(J);

			FSHChapter K;
			K.Route = TEXT("greatocean");
			K.Number = TEXT("CHAPTER ELEVEN");
			K.Title = TEXT("The Great Ocean Road");
			K.Where = TEXT("Great Ocean Road  ·  Lorne to Wye River, Victoria, Australia  ·  December, morning  ·  keep left");
			K.Text = TEXT("Built by hand by soldiers home from the First World War, a memorial to the ones who did not come home.\n"
				"Out of Lorne the road clings to the foot of the Otways: the Southern Ocean on your left, the gum forest on your right.\n"
				"Keep left. The bends are tight and the edge is close.");
			K.Outro = TEXT("Wye River: a pub, a beach, and the long swell coming in.");
			K.From = TEXT("Lorne");
			K.To = TEXT("Wye River");
			K.DayOfYear = 355;      // 21 December
			K.LocalHours = 9.5f;    // 9:30 am
			K.UtcOffset = -11.f;    // Australian eastern daylight time
			K.Haze = 0.3f;
			K.bClouds = true;
			K.Difficulty = 3;
			K.bKeepLeft = true;
			K.Autumn = 1.f;         // not autumn: the blue-grey of the gum leaves
			K.AutumnA = FLinearColor(0.62f, 0.54f, 0.72f);
			K.AutumnB = FLinearColor(0.56f, 0.50f, 0.60f);
			List.Add(K);
		}
		return List;
	}

	inline int32 Find(const FString& Route)
	{
		const TArray<FSHChapter>& C = Chapters();
		for (int32 I = 0; I < C.Num(); ++I) if (C[I].Route == Route) return I;
		return INDEX_NONE;
	}
}
