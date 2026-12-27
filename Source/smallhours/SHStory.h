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
			List.Add(E);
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
