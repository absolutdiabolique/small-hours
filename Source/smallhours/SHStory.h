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
