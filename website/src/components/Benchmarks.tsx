import { ChevronLeft, ChevronRight } from "lucide-react";
import { useState } from "react";
import { useLanguage } from "../config/language";
import { REPOSITORY } from "../config/links";
import { cn } from "../lib/cn";

const charts = ["throughput", "latency", "tail-latency", "memory"] as const;
const control = "min-h-11 border border-line px-3 text-sm hover:border-mint";

export function Benchmarks() {
    const { language, copy: { benchmarks } } = useLanguage();
    const [active, setActive] = useState(0);
    const chartUrl = `${import.meta.env.BASE_URL}benchmarks/${charts[active]}.png`;
    const docsAnchor = language === "ru" ? "сравнение-с-nginx" : "comparison-with-nginx";

    function step(direction: number) {
        setActive((current) => (current + direction + charts.length) % charts.length);
    }

    return (
        <section id="benchmarks" aria-labelledby="benchmarks-heading" className="section wrap">
            <div className="grid items-start gap-6 border-t border-line pt-7 lg:grid-cols-[minmax(0,1fr)_minmax(0,2.2fr)] lg:gap-10">
                <div>
                    <h2 id="benchmarks-heading" className="text-3xl leading-none tracking-tight md:text-4xl">
                        {benchmarks.heading}
                    </h2>
                    <p className="mt-3 max-w-xs text-sm text-muted">{benchmarks.intro}</p>
                    <a
                        className="mt-4 inline-flex text-sm text-mint underline decoration-line underline-offset-4 hover:decoration-mint"
                        href={`${REPOSITORY.docsUrl[language]}#${docsAnchor}`}
                    >
                        {benchmarks.details}
                    </a>
                </div>

                <div className="min-w-0">
                    <figure id="benchmark-chart" className="m-0">
                        <a href={chartUrl} aria-label={`${benchmarks.open} · ${benchmarks.metrics[active]}`}>
                            <img
                                className="h-auto w-full [image-rendering:auto]"
                                src={chartUrl}
                                alt={`${benchmarks.metrics[active]} · ${benchmarks.heading}`}
                                width={1760}
                                height={864}
                                loading="lazy"
                                decoding="async"
                            />
                        </a>
                    </figure>

                    <div className="mt-3 grid grid-cols-[minmax(0,1fr)_auto] items-end gap-2 sm:flex sm:flex-wrap sm:items-center sm:justify-between">
                        <div role="group" aria-label={benchmarks.metricsLabel} className="grid grid-cols-2 gap-1.5 sm:flex sm:flex-wrap">
                            {charts.map((chart, index) => (
                                <button
                                    key={chart}
                                    type="button"
                                    aria-controls="benchmark-chart"
                                    aria-pressed={active === index}
                                    onClick={() => setActive(index)}
                                    className={cn(
                                        control,
                                        "max-sm:px-2",
                                        active === index && "border-mint bg-surface text-mint",
                                    )}
                                >
                                    {benchmarks.metrics[index]}
                                </button>
                            ))}
                        </div>
                        <div className="flex gap-1.5">
                            <button
                                type="button"
                                className={control}
                                aria-label={benchmarks.previous}
                                aria-controls="benchmark-chart"
                                onClick={() => step(-1)}
                            >
                                <ChevronLeft aria-hidden="true" size={18} />
                            </button>
                            <button
                                type="button"
                                className={control}
                                aria-label={benchmarks.next}
                                aria-controls="benchmark-chart"
                                onClick={() => step(1)}
                            >
                                <ChevronRight aria-hidden="true" size={18} />
                            </button>
                        </div>
                    </div>
                    <span role="status" className="sr-only">{benchmarks.metrics[active]}</span>
                </div>
            </div>
        </section>
    );
}
